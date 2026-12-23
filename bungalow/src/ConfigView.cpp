#include "ConfigView.h"
#include "BungalowApp.h"
#include "SPTextElement.h"
#include "SPHBoxElement.h"
#include "SPVBoxElement.h"
#include "SPInputElement.h"
#include "app/AppContext.h"
#include "app/musicbrainz/MusicBrainzService.h"
#include "app/mopidy/MopidyMusicService.h"
#include "service/ServiceManager.h"
#include "plugin/PluginManager.h"
#include "SPEventArgs.h"
#include "SPWindowElement.h"
#include "SPColor.h"
#include "SPSkin.h"
#include "SPModernSkin.h"
#include "SPClassicSkin.h"
#include "SPFrutigerAeroSkin.h"
#include "SPAppManager.h"
#include "SPAeroColorSlider.h"
#include "SPGraphicsContext.h"
#include "PlatformUi.h"
#include "DownloadManager.h"
#include "playlist/Upsl.h"

#include <nlohmann/json.hpp>
#include <cstdint>

#include <fstream>
#include <sstream>

namespace space {
namespace views {

static const SPColor kSelectedColor   = SPColor( 60, 100, 220, 220);
static const SPColor kDeselectedColor = SPColor(160, 160, 160, 255);

// ── helpers ───────────────────────────────────────────────────────────────────

static void applyToggleButton(SPButtonElement* btn, bool active,
                               const string& onLabel, const string& offLabel)
{
    if (!btn) return;
    btn->setInnerText(active ? onLabel : offLabel);
    btn->setBackgroundColor(active ? kSelectedColor : kDeselectedColor);
}

static SPTextElement* makeLabel(SPElement* parent, const string& text, int height) {
    auto *lbl = new SPTextElement(parent);
    lbl->setInnerText(text);
    lbl->setHeight(height);
    parent->appendChild(lbl);
    return lbl;
}

static SPButtonElement* makeButton(SPElement* parent, const string& label,
                                   int width, int height) {
    auto *btn = new SPButtonElement(parent);
    btn->setInnerText(label);
    btn->setWidth(width);
    btn->setHeight(height);
    parent->appendChild(btn);
    return btn;
}

static SPDropdownElement* makeDropdown(SPElement* parent, int width, int height) {
    auto *dropdown = new SPDropdownElement(parent);
    dropdown->setWidth(width);
    dropdown->setHeight(height);
    parent->appendChild(dropdown);
    return dropdown;
}

// ── constructor ───────────────────────────────────────────────────────────────

ConfigView::ConfigView() {}

ConfigView::ConfigView(SPElement *parent) : SPViewElement(parent) {
    this->clipView = false;
    this->setUri("bungalow:config");
    this->setPadding({ 16, 16, 16, 16 });
    this->setGap(8);

    makeLabel(this, "Settings", 36);

    // ── Appearance section ─────────────────────────────────────────────────
    makeLabel(this, "Appearance", 20);

    auto *modeRow = new SPHBoxElement(this);
    modeRow->setHeight(28);
    modeRow->setGap(6);
    this->appendChild(modeRow);

    m_lightButton = makeButton(modeRow, "Light Mode", 90, 28);
    m_lightButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onLightClicked),
        this, m_lightButton
    );

    m_darkButton = makeButton(modeRow, "Dark Mode", 90, 28);
    m_darkButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onDarkClicked),
        this, m_darkButton
    );

    
    m_glossyButton = makeButton(this, "Glossy: On", 110, 28);
    m_glossyButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onGlossyClicked),
        this, m_glossyButton
    );

    // ── Button Style section ───────────────────────────────────────────────
    makeLabel(this, "Button Style", 20);

    m_buttonStyleDropdown = makeDropdown(this, 160, 28);
    m_buttonStyleDropdown->setOptions({
        { std::to_string(kButtonFlat),           "Flat"            },
        { std::to_string(kButtonGradient),       "Gradient"        },
        { std::to_string(kButtonModernGradient), "Modern Gradient" },
        { std::to_string(kButtonAqua),           "Aqua"            },
    });
    m_buttonStyleDropdown->onChange = [this](const string& value) {
        m_pendingButtonStyle = static_cast<SPButtonStyle>(std::stoi(value));
        this->invalidate();
    };

    // ── Tint Color section ─────────────────────────────────────────────────
    //makeLabel(this, "Tint Color", 20);

    m_colorChooser = new SPColorChooser(this);
    // this->appendChild(m_colorChooser);
    // When a tint swatch is picked, sync H+S into the Aero sliders.
    // Lightness is kept unchanged so the user's brightness setting is preserved.
    m_colorChooser->onChange = [this](const SPColor& c) {
        float h, s, l;
        c.toHSL(h, s, l);
        m_pendingAeroHue        = h;
        m_pendingAeroSaturation = s;
        if (m_hueSlider)        m_hueSlider->setValue(h);
        if (m_saturationSlider) m_saturationSlider->setValue(s);
        syncSliderContext();
        this->invalidate();
    };

    // ── Skin section ───────────────────────────────────────────────────────
    makeLabel(this, "Skin", 20);

    m_skinDropdown = makeDropdown(this, 160, 28);
    m_skinDropdown->addOption("classic",       "Classic");
    m_skinDropdown->addOption("modern",        "Modern");
    m_skinDropdown->addOption("frutiger-aero", "Frutiger Aero");
    // XML skins (SPXmlSkin) installed as app bundles, e.g. "Modern Skin" (modern.skin)
    for (const SPAppExtension* ext : SPAppManager::instance().getExtensions("Skin"))
        m_skinDropdown->addOption(ext->identifier, ext->getName());
    m_skinDropdown->onChange = [this](const string& value) {
        m_pendingSkinType = value;
        updateAeroSectionVisibility();
        this->invalidate();
    };

    // ── Frutiger Aero options (hidden unless aero skin active) ─────────────
    m_aeroSection = new SPVBoxElement(this);
    m_aeroSection->setGap(8);
    this->appendChild(m_aeroSection);

    makeLabel(m_aeroSection, "Aero Header / Footer Style", 18);

    auto* headerStyleRow = new SPHBoxElement(m_aeroSection);
    headerStyleRow->setHeight(28);
    headerStyleRow->setGap(4);
    this->appendChild(headerStyleRow);

    m_aeroHeaderSolidBtn = makeButton(headerStyleRow, "Solid", 56, 28);
    m_aeroHeaderSolidBtn->addEventListener("click",
        reinterpret_cast<SPCallback>(&ConfigView::onAeroHeaderSolidClicked),
        this, m_aeroHeaderSolidBtn);

    m_aeroHeaderGradientBtn = makeButton(headerStyleRow, "WMP9", 56, 28);
    m_aeroHeaderGradientBtn->addEventListener("click",
        reinterpret_cast<SPCallback>(&ConfigView::onAeroHeaderGradientClicked),
        this, m_aeroHeaderGradientBtn);

    m_aeroHeaderGlossyBtn = makeButton(headerStyleRow, "WMP10", 60, 28);
    m_aeroHeaderGlossyBtn->addEventListener("click",
        reinterpret_cast<SPCallback>(&ConfigView::onAeroHeaderGlossyClicked),
        this, m_aeroHeaderGlossyBtn);

    m_aeroHeaderAccentGlossyBtn = makeButton(headerStyleRow, "WMP11b", 68, 28);
    m_aeroHeaderAccentGlossyBtn->addEventListener("click",
        reinterpret_cast<SPCallback>(&ConfigView::onAeroHeaderAccentGlossyClicked),
        this, m_aeroHeaderAccentGlossyBtn);

    m_aeroHeaderDarkGlossyBtn = makeButton(headerStyleRow, "WMP11", 60, 28);
    m_aeroHeaderDarkGlossyBtn->addEventListener("click",
        reinterpret_cast<SPCallback>(&ConfigView::onAeroHeaderDarkGlossyClicked),
        this, m_aeroHeaderDarkGlossyBtn);

    makeLabel(m_aeroSection, "Hue", 18);
    m_hueSlider = new SPAeroColorSlider(m_aeroSection, SPAeroColorSlider::Type::Hue);
    m_hueSlider->setHeight(20);
    //this->appendChild(m_hueSlider);
    m_hueSlider->onChange = [this](float v) {
        m_pendingAeroHue = v;
        syncSliderContext();
        // Mirror current hue+sat into color chooser so the selected swatch tracks
        if (m_colorChooser)
            m_colorChooser->setSelectedColor(
                SPColor::fromHSL(m_pendingAeroHue, m_pendingAeroSaturation, 0.55f, 255));
        this->invalidate();
    };

    makeLabel(m_aeroSection, "Saturation", 18);
    m_saturationSlider = new SPAeroColorSlider(m_aeroSection, SPAeroColorSlider::Type::Saturation);
    m_saturationSlider->setHeight(20);
    //this->appendChild(m_saturationSlider);
    m_saturationSlider->onChange = [this](float v) {
        m_pendingAeroSaturation = v;
        syncSliderContext();
        if (m_colorChooser)
            m_colorChooser->setSelectedColor(
                SPColor::fromHSL(m_pendingAeroHue, m_pendingAeroSaturation, 0.55f, 255));
        this->invalidate();
    };

    makeLabel(m_aeroSection, "Lightness", 18);
    m_lightnessSlider = new SPAeroColorSlider(m_aeroSection, SPAeroColorSlider::Type::Lightness);
    m_lightnessSlider->setHeight(20);
    //this->appendChild(m_lightnessSlider);
    m_lightnessSlider->onChange = [this](float v) {
        m_pendingAeroLightness = v;
        this->invalidate();
    };

    // ── Address bar section ────────────────────────────────────────────────
    makeLabel(this, "Address Bar", 20);

    m_fullWidthAddressBarButton = makeButton(this, "Full Width: On", 140, 28);
    m_fullWidthAddressBarButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onFullWidthAddressBarClicked),
        this, m_fullWidthAddressBarButton
    );

    // ── Links section ──────────────────────────────────────────────────────
    makeLabel(this, "Web Links", 20);

    m_forceExternalLinksButton = makeButton(this, "Open in System Browser: Off", 220, 28);
    m_forceExternalLinksButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onForceExternalLinksClicked),
        this, m_forceExternalLinksButton
    );

    // ── Developer section ──────────────────────────────────────────────────
    makeLabel(this, "Developer", 20);

    m_developerModeButton = makeButton(this, "Developer Mode: Off", 160, 28);
    m_developerModeButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onDeveloperModeClicked),
        this, m_developerModeButton
    );

    // ── Save button ────────────────────────────────────────────────────────
    m_saveButton = makeButton(this, "Save Changes", 120, 28);
    m_saveButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onSaveClicked),
        this, m_saveButton
    );

    // ── Downloads Folder section ───────────────────────────────────────────
    makeLabel(this, "Downloads Folder", 20);

    auto* dlRow = new SPHBoxElement(this);
    dlRow->setHeight(28);
    dlRow->setGap(6);
    this->appendChild(dlRow);

    m_downloadsFolderInput = new SPInputElement(dlRow);
    m_downloadsFolderInput->setFlex(1);
    m_downloadsFolderInput->setHeight(28);
    dlRow->appendChild(m_downloadsFolderInput);

    m_browseDownloadsBtn = makeButton(dlRow, "Browse…", 72, 28);
    m_browseDownloadsBtn->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onBrowseDownloadsClicked),
        this, m_browseDownloadsBtn
    );

    // ── Music Folder section ───────────────────────────────────────────────
    makeLabel(this, "Music Folder", 20);

    auto* musicRow = new SPHBoxElement(this);
    musicRow->setHeight(28);
    musicRow->setGap(6);
    this->appendChild(musicRow);

    m_musicFolderInput = new SPInputElement(musicRow);
    m_musicFolderInput->setFlex(1);
    m_musicFolderInput->setHeight(28);
    musicRow->appendChild(m_musicFolderInput);

    m_browseMusicBtn = makeButton(musicRow, "Browse…", 72, 28);
    m_browseMusicBtn->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onBrowseMusicClicked),
        this, m_browseMusicBtn
    );

    // ── Federated Handle section ───────────────────────────────────────────
    // New playlists are shared as musik:federated:user:<handle>:playlist:<id>.
    makeLabel(this, "Federated Handle (@user@instance)", 20);

    m_federatedHandleInput = new SPInputElement(this);
    m_federatedHandleInput->setId("federatedHandleInput");
    m_federatedHandleInput->setHeight(28);
    this->appendChild(m_federatedHandleInput);

    // ── Playlist host section ──────────────────────────────────────────────
    // Where new playlists are kept: this computer, or a git repository each.
    makeLabel(this, "Playlist host (empty for this computer, or where to make a git repository per playlist,"
                    " e.g. git@github.com:you or https://gitlab.com/you, or rad for Radicle)", 20);

    m_playlistHostInput = new SPInputElement(this);
    m_playlistHostInput->setId("playlistHostInput");
    m_playlistHostInput->setHeight(28);
    this->appendChild(m_playlistHostInput);

    makeLabel(this, "Radicle (how to run rad and git: empty for the default, native, or wsl -d <distribution>)", 20);

    m_radicleCommandInput = new SPInputElement(this);
    m_radicleCommandInput->setId("radicleCommandInput");
    m_radicleCommandInput->setHeight(28);
    this->appendChild(m_radicleCommandInput);

    // ── MusicBrainz section ────────────────────────────────────────────────
    makeLabel(this, "MusicBrainz Contact (optional e-mail or URL, sent to MusicBrainz)", 20);

    m_musicBrainzContactInput = new SPInputElement(this);
    m_musicBrainzContactInput->setId("musicBrainzContactInput");
    m_musicBrainzContactInput->setHeight(28);
    this->appendChild(m_musicBrainzContactInput);

    // ── YouTube section ────────────────────────────────────────────────────
    makeLabel(this, "YouTube Data API Key (optional, searches YouTube through the API)", 20);

    m_youTubeApiKeyInput = new SPInputElement(this);
    m_youTubeApiKeyInput->setId("youTubeApiKeyInput");
    m_youTubeApiKeyInput->setHeight(28);
    this->appendChild(m_youTubeApiKeyInput);

    // ── Services section ───────────────────────────────────────────────────
    // Which services find and play music. A turned-off one stays installed
    // but is never asked.
    makeLabel(this, "Services (the ones used to find and play music)", 20);
    if (auto* services = app::serviceManager()) {
        for (auto* service : services->getAllServices<service::Service>()) {
            ServiceToggle toggle;
            toggle.id = service->getId();
            toggle.name = service->getName();
            toggle.button = makeButton(this, toggle.name, 220, 28);
            toggle.button->addEventListener(
                "click",
                reinterpret_cast<SPCallback>(&ConfigView::onServiceClicked),
                this, toggle.button
            );
            m_serviceToggles.push_back(std::move(toggle));
        }
    }

    // ── Mopidy section ─────────────────────────────────────────────────────
    // Mopidy plays through a music server, on Windows one running in WSL.
    makeLabel(this, "Mopidy server URL (empty for http://127.0.0.1:6680/mopidy/rpc)", 20);

    m_mopidyEndpointInput = new SPInputElement(this);
    m_mopidyEndpointInput->setId("mopidyEndpointInput");
    m_mopidyEndpointInput->setHeight(28);
    this->appendChild(m_mopidyEndpointInput);

    m_mopidyAutoStartButton = makeButton(this, "Start Mopidy in WSL when needed: On", 260, 28);
    m_mopidyAutoStartButton->addEventListener(
        "click",
        reinterpret_cast<SPCallback>(&ConfigView::onMopidyAutoStartClicked),
        this, m_mopidyAutoStartButton
    );

    makeLabel(this, "WSL distribution running Mopidy (empty for the default one)", 20);

    m_mopidyDistroInput = new SPInputElement(this);
    m_mopidyDistroInput->setId("mopidyDistroInput");
    m_mopidyDistroInput->setHeight(28);
    this->appendChild(m_mopidyDistroInput);

    makeLabel(this, "Command that starts Mopidy in WSL (empty for mopidy)", 20);

    m_mopidyCommandInput = new SPInputElement(this);
    m_mopidyCommandInput->setId("mopidyCommandInput");
    m_mopidyCommandInput->setHeight(28);
    this->appendChild(m_mopidyCommandInput);

    // ── Apps section ───────────────────────────────────────────────────────
    // The settings that plugins declare in their manifests.
    if (auto* plugins = app::pluginManager()) {
        for (const plugin::PluginInfo& info : plugins->plugins()) {
            if (info.settings.empty()) continue;
            makeLabel(this, info.name, 24);
            for (const plugin::SettingDefinition& setting : info.settings) {
                AppSettingRow row;
                row.appId = info.id;
                row.key = setting.key;
                row.title = setting.title;
                row.type = static_cast<int>(setting.type);
                makeLabel(this, setting.description.empty() ? setting.title
                                                            : setting.title + " (" + setting.description + ")", 20);
                if (setting.type == plugin::SettingDefinition::Type::Bool) {
                    row.toggle = makeButton(this, setting.title, 260, 28);
                    row.toggle->addEventListener(
                        "click",
                        reinterpret_cast<SPCallback>(&ConfigView::onAppSettingClicked),
                        this, row.toggle
                    );
                } else {
                    row.input = new SPInputElement(this);
                    row.input->setHeight(28);
                    this->appendChild(row.input);
                }
                m_appSettings.push_back(std::move(row));
            }
        }
    }

    loadSettings();
}

ConfigView::~ConfigView() {}

// ── URI handling ──────────────────────────────────────────────────────────────

bool ConfigView::acceptsUri(const string& uri) {
    return uri == "bungalow:config" || uri.rfind("bungalow:config", 0) == 0;
}

void ConfigView::navigate(const string& uri) {
    this->setUri(uri);
}

void ConfigView::setVisible(bool value) {
    SPViewElement::setVisible(value);
    // Refresh pending values from disk so saving here doesn't overwrite
    // colour changes made elsewhere (e.g. the PlayerView sliders).
    if (value)
        loadSettings();
}

// ── Settings path ─────────────────────────────────────────────────────────────

string ConfigView::getSettingsPath() {
    return platform::userDataDir() + "/settings.json";
}

string ConfigView::getFederatedHandle() {
    std::ifstream file(getSettingsPath());
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        try {
            nlohmann::json obj = nlohmann::json::parse(ss.str());
            if (obj.contains("federatedHandle") && obj.at("federatedHandle").is_string()) {
                const string handle = obj.at("federatedHandle").get<string>();
                if (playlist::Upsl::isValidHandle(handle)) return handle;
            }
        } catch (...) {}
    }
    return playlist::Upsl::defaultHandle();
}

bool ConfigView::getForceExternalLinks() {
    std::ifstream file(getSettingsPath());
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        try {
            nlohmann::json obj = nlohmann::json::parse(ss.str());
            if (obj.contains("forceExternalLinks") && obj.at("forceExternalLinks").is_boolean())
                return obj.at("forceExternalLinks").get<bool>();
        } catch (...) {}
    }
    return false;
}

string ConfigView::getMusicBrainzContact() {
    std::ifstream file(getSettingsPath());
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        try {
            nlohmann::json obj = nlohmann::json::parse(ss.str());
            if (obj.contains("musicBrainzContact") && obj.at("musicBrainzContact").is_string())
                return obj.at("musicBrainzContact").get<string>();
        } catch (...) {}
    }
    return "";
}

string ConfigView::getYouTubeApiKey() {
    std::ifstream file(getSettingsPath());
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        try {
            nlohmann::json obj = nlohmann::json::parse(ss.str());
            if (obj.contains("youTubeApiKey") && obj.at("youTubeApiKey").is_string())
                return obj.at("youTubeApiKey").get<string>();
        } catch (...) {}
    }
    return "";
}

static nlohmann::json readSettings() {
    std::ifstream file(ConfigView::getSettingsPath());
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        const nlohmann::json obj = nlohmann::json::parse(ss.str(), nullptr, false);
        if (obj.is_object()) return obj;
    }
    return nlohmann::json::object();
}

static string stringSetting(const char* key, const string& fallback) {
    const nlohmann::json obj = readSettings();
    return obj.contains(key) && obj.at(key).is_string() ? obj.at(key).get<string>() : fallback;
}

string ConfigView::getPlaylistHost() {
    const string host = stringSetting("playlistHost", "");
    const size_t begin = host.find_first_not_of(" 	");
    return begin == string::npos ? string() : host.substr(begin, host.find_last_not_of(" 	") - begin + 1);
}

string ConfigView::getRadicleCommand() {
    const string command = stringSetting("radicleCommand", "");
    const size_t begin = command.find_first_not_of(" \t");
    return begin == string::npos ? string() : command.substr(begin, command.find_last_not_of(" \t") - begin + 1);
}

string ConfigView::getMopidyEndpoint() {
    return stringSetting("mopidyEndpoint", "");
}

string ConfigView::getMopidyWslDistro() {
    return stringSetting("mopidyWslDistro", "");
}

string ConfigView::getMopidyCommand() {
    return stringSetting("mopidyCommand", "");
}

bool ConfigView::getMopidyAutoStart() {
    const nlohmann::json obj = readSettings();
    return obj.contains("mopidyAutoStart") && obj.at("mopidyAutoStart").is_boolean()
        ? obj.at("mopidyAutoStart").get<bool>() : true;
}

map<string, bool> ConfigView::getServiceChoices() {
    map<string, bool> choices;
    const nlohmann::json obj = readSettings();
    if (obj.contains("services") && obj.at("services").is_object())
        for (const auto& [id, value] : obj.at("services").items())
            if (value.is_boolean()) choices[id] = value.get<bool>();
    return choices;
}

void ConfigView::applyServiceChoices(service::ServiceManager& services) {
    for (const auto& [id, enabled] : getServiceChoices())
        services.setEnabled(id, enabled);
}

// ── Button state helpers ──────────────────────────────────────────────────────

void ConfigView::updateModeButtons() {
    if (m_lightButton)
        m_lightButton->setBackgroundColor(
            m_pendingScheme == SP_COLOR_SCHEME_LIGHT ? kSelectedColor : kDeselectedColor);
    if (m_darkButton)
        m_darkButton->setBackgroundColor(
            m_pendingScheme == SP_COLOR_SCHEME_DARK ? kSelectedColor : kDeselectedColor);
}

void ConfigView::updateServiceButtons() {
    for (const ServiceToggle& toggle : m_serviceToggles)
        applyToggleButton(toggle.button, toggle.pending,
                          toggle.name + ": On", toggle.name + ": Off");
}

void ConfigView::updateMopidyAutoStartButton() {
    applyToggleButton(m_mopidyAutoStartButton, m_pendingMopidyAutoStart,
                      "Start Mopidy in WSL when needed: On", "Start Mopidy in WSL when needed: Off");
}

void ConfigView::updateGlossyButton() {
    applyToggleButton(m_glossyButton, m_pendingGlossy, "Glossy: On", "Glossy: Off");
}

void ConfigView::updateAeroHeaderStyleButtons() {
    auto set = [&](SPButtonElement* btn, AeroHeaderStyle style) {
        if (btn) btn->setBackgroundColor(
            m_pendingAeroHeaderStyle == style ? kSelectedColor : kDeselectedColor);
    };
    set(m_aeroHeaderSolidBtn,        kAeroHeaderSolid);
    set(m_aeroHeaderGradientBtn,     kAeroHeaderGradient);
    set(m_aeroHeaderGlossyBtn,       kAeroHeaderGlossy);
    set(m_aeroHeaderAccentGlossyBtn, kAeroHeaderAccentGlossy);
    set(m_aeroHeaderDarkGlossyBtn,   kAeroHeaderDarkGlossy);
}

void ConfigView::updateAeroSectionVisibility() {
    if (!m_aeroSection) return;
    bool show = (m_pendingSkinType == "frutiger-aero");
    m_aeroSection->setVisible(show);
}

void ConfigView::syncSliderContext() {
    if (m_saturationSlider) m_saturationSlider->setLinkedHue(m_pendingAeroHue);
    if (m_lightnessSlider) {
        m_lightnessSlider->setLinkedHue(m_pendingAeroHue);
        m_lightnessSlider->setLinkedSat(m_pendingAeroSaturation);
    }
}

// ── Load / Save ───────────────────────────────────────────────────────────────

void ConfigView::loadSettings() {
    m_pendingScheme = SP_COLOR_SCHEME_LIGHT;
    m_pendingGlossy = true;

    std::ifstream file(getSettingsPath());
    if (file.is_open()) {
        std::ostringstream ss;
        ss << file.rdbuf();
        file.close();

        try {
            nlohmann::json obj = nlohmann::json::parse(ss.str());

            if (obj.contains("tintColor") && m_colorChooser) {
                string hex = obj.at("tintColor").get<string>();
                m_colorChooser->setSelectedColor(SPColor(hex));
            }
            if (obj.contains("colorScheme"))
                m_pendingScheme = static_cast<short>(obj.at("colorScheme").get<std::int64_t>());
            if (obj.contains("glossy"))
                m_pendingGlossy = obj.at("glossy").get<bool>();
            if (obj.contains("developerMode"))
                m_pendingDeveloperMode = obj.at("developerMode").get<bool>();
            if (obj.contains("skinType"))
                m_pendingSkinType = obj.at("skinType").get<string>();
            if (obj.contains("fullWidthAddressBar"))
                m_pendingFullWidthAddressBar = obj.at("fullWidthAddressBar").get<bool>();
            if (obj.contains("forceExternalLinks"))
                m_pendingForceExternalLinks = obj.at("forceExternalLinks").get<bool>();
            if (obj.contains("downloadsFolder") && m_downloadsFolderInput)
                m_downloadsFolderInput->setValue(
                    obj.at("downloadsFolder").get<string>());
            if (obj.contains("musicFolder") && m_musicFolderInput)
                m_musicFolderInput->setValue(
                    obj.at("musicFolder").get<string>());

            // Frutiger Aero colour params
            if (obj.contains("aeroHue"))
                m_pendingAeroHue = static_cast<float>(obj.at("aeroHue").get<double>());
            if (obj.contains("aeroSaturation"))
                m_pendingAeroSaturation = static_cast<float>(obj.at("aeroSaturation").get<double>());
            if (obj.contains("aeroLightness"))
                m_pendingAeroLightness = static_cast<float>(obj.at("aeroLightness").get<double>());
            if (obj.contains("aeroHeaderStyle"))
                m_pendingAeroHeaderStyle = static_cast<AeroHeaderStyle>(
                    obj.at("aeroHeaderStyle").get<std::int64_t>());
            if (obj.contains("buttonStyle"))
                m_pendingButtonStyle = static_cast<SPButtonStyle>(
                    obj.at("buttonStyle").get<std::int64_t>());
        } catch (...) {}
    }

    // Apply loaded values to slider widgets
    if (m_hueSlider)        m_hueSlider->setValue(m_pendingAeroHue);
    if (m_saturationSlider) m_saturationSlider->setValue(m_pendingAeroSaturation);
    if (m_lightnessSlider)  m_lightnessSlider->setValue(m_pendingAeroLightness);
    syncSliderContext();
    // Sync color chooser to reflect the loaded HSL values
    if (m_colorChooser)
        m_colorChooser->setSelectedColor(
            SPColor::fromHSL(m_pendingAeroHue, m_pendingAeroSaturation, 0.55f, 255));

    updateModeButtons();
    updateGlossyButton();
    if (m_buttonStyleDropdown)
        m_buttonStyleDropdown->setSelectedValue(std::to_string(m_pendingButtonStyle));
    if (m_skinDropdown)
        m_skinDropdown->setSelectedValue(m_pendingSkinType);
    updateDeveloperModeButton();
    updateFullWidthAddressBarButton();
    updateForceExternalLinksButton();
    updateAeroHeaderStyleButtons();
    updateAeroSectionVisibility();

    if (m_downloadsFolderInput && m_downloadsFolderInput->getValue().empty())
        m_downloadsFolderInput->setValue(DownloadManager::getDownloadsFolder());
    if (m_musicFolderInput && m_musicFolderInput->getValue().empty())
        m_musicFolderInput->setValue(DownloadManager::getMusicFolder());
    if (m_federatedHandleInput)
        m_federatedHandleInput->setValue(getFederatedHandle());
    if (m_playlistHostInput)
        m_playlistHostInput->setValue(getPlaylistHost());
    if (m_radicleCommandInput)
        m_radicleCommandInput->setValue(getRadicleCommand());
    if (m_musicBrainzContactInput)
        m_musicBrainzContactInput->setValue(getMusicBrainzContact());
    if (m_youTubeApiKeyInput)
        m_youTubeApiKeyInput->setValue(getYouTubeApiKey());
    if (m_mopidyEndpointInput)
        m_mopidyEndpointInput->setValue(getMopidyEndpoint());
    if (m_mopidyDistroInput)
        m_mopidyDistroInput->setValue(getMopidyWslDistro());
    if (m_mopidyCommandInput)
        m_mopidyCommandInput->setValue(getMopidyCommand());
    m_pendingMopidyAutoStart = getMopidyAutoStart();
    updateMopidyAutoStartButton();
    // What the services are now, which is what the settings said when they
    // were last applied.
    if (auto* services = app::serviceManager())
        for (ServiceToggle& toggle : m_serviceToggles)
            toggle.pending = services->isEnabled(toggle.id);
    updateServiceButtons();
    loadAppSettings();
}

/// The effective value of each app setting: what the user saved, else the default.
void ConfigView::loadAppSettings() {
    auto* plugins = app::pluginManager();
    if (!plugins || m_appSettings.empty()) return;
    const plugin::AppSettingsStore store(plugins->settingsFile());
    const auto infos = plugins->plugins();
    for (AppSettingRow& row : m_appSettings) {
        nlohmann::json value = store.get(row.appId, row.key);
        // The default, for a value that is not there or not of the declared type.
        const plugin::SettingDefinition* definition = nullptr;
        for (const plugin::PluginInfo& info : infos) {
            if (info.id != row.appId) continue;
            for (const plugin::SettingDefinition& d : info.settings)
                if (d.key == row.key) definition = &d;
        }
        const auto type = static_cast<plugin::SettingDefinition::Type>(row.type);
        const bool fits =
            (type == plugin::SettingDefinition::Type::Bool && value.is_boolean()) ||
            (type == plugin::SettingDefinition::Type::Int && value.is_number_integer()) ||
            ((type == plugin::SettingDefinition::Type::String || type == plugin::SettingDefinition::Type::Secret) &&
             value.is_string());
        if (!fits) value = definition ? definition->defaultValue : nlohmann::json();

        if (row.toggle) {
            row.pending = value.is_boolean() && value.get<bool>();
        } else if (row.input) {
            row.input->setValue(value.is_string() ? value.get<string>()
                                : value.is_number_integer() ? std::to_string(value.get<std::int64_t>())
                                                            : string());
        }
    }
    updateAppSettingButtons();
}

/// Puts the app settings into `root` ("apps" -> plugin id -> key). An empty field
/// removes the value, so the plugin's default applies again.
void ConfigView::saveAppSettings(nlohmann::json& root) {
    if (m_appSettings.empty()) return;
    if (!root["apps"].is_object()) root["apps"] = nlohmann::json::object();
    nlohmann::json& apps = root["apps"];
    for (const AppSettingRow& row : m_appSettings) {
        if (!apps[row.appId].is_object()) apps[row.appId] = nlohmann::json::object();
        nlohmann::json& entry = apps[row.appId];
        if (row.toggle) {
            entry[row.key] = row.pending;
            continue;
        }
        if (!row.input) continue;
        const string text = row.input->getValue();
        if (text.empty()) {
            entry.erase(row.key);
        } else if (static_cast<plugin::SettingDefinition::Type>(row.type) == plugin::SettingDefinition::Type::Int) {
            try {
                size_t used = 0;
                const long long number = std::stoll(text, &used);
                if (used == text.size()) entry[row.key] = number; // anything else is not saved
            } catch (...) {}
        } else {
            entry[row.key] = text;
        }
    }
}

void ConfigView::updateAppSettingButtons() {
    for (const AppSettingRow& row : m_appSettings)
        if (row.toggle) applyToggleButton(row.toggle, row.pending, row.title + ": On", row.title + ": Off");
}

int ConfigView::onAppSettingClicked(SPObject* sender, SPEventArgs* /*e*/) {
    for (AppSettingRow& row : m_appSettings) {
        if (static_cast<SPObject*>(row.toggle) != sender) continue;
        row.pending = !row.pending;
        break;
    }
    updateAppSettingButtons();
    this->invalidate();
    return 0;
}

void ConfigView::saveSettings() {
    if (!m_colorChooser) return;

    SPColor color = m_colorChooser->getSelectedColor();

    // Merge into the existing file so keys owned elsewhere (showPlayQueue) survive.
    nlohmann::json obj = nlohmann::json::object();
    {
        std::ifstream in(getSettingsPath());
        if (in.is_open()) {
            std::ostringstream ss;
            ss << in.rdbuf();
            try {
                nlohmann::json existing = nlohmann::json::parse(ss.str());
                if (existing.is_object()) obj = std::move(existing);
            } catch (...) {}
        }
    }
    obj["tintColor"]            = color.toHTMLColor();
    obj["colorScheme"]          = m_pendingScheme;
    obj["glossy"]               = m_pendingGlossy;
    obj["developerMode"]        = m_pendingDeveloperMode;
    obj["skinType"]             = m_pendingSkinType;
    obj["fullWidthAddressBar"]  = m_pendingFullWidthAddressBar;
    obj["forceExternalLinks"]   = m_pendingForceExternalLinks;
    obj["aeroHue"]              = static_cast<double>(m_pendingAeroHue);
    obj["aeroSaturation"]       = static_cast<double>(m_pendingAeroSaturation);
    obj["aeroLightness"]        = static_cast<double>(m_pendingAeroLightness);
    obj["aeroHeaderStyle"]      = static_cast<int>(m_pendingAeroHeaderStyle);
    obj["buttonStyle"]          = static_cast<int>(m_pendingButtonStyle);
    if (m_downloadsFolderInput && !m_downloadsFolderInput->getValue().empty())
        obj["downloadsFolder"] = m_downloadsFolderInput->getValue();
    if (m_musicFolderInput && !m_musicFolderInput->getValue().empty())
        obj["musicFolder"] = m_musicFolderInput->getValue();
    // An invalid handle is not saved; the field shows the current one again on load.
    if (m_federatedHandleInput && playlist::Upsl::isValidHandle(m_federatedHandleInput->getValue()))
        obj["federatedHandle"] = m_federatedHandleInput->getValue();
    if (m_playlistHostInput)
        obj["playlistHost"] = m_playlistHostInput->getValue();
    if (m_radicleCommandInput)
        obj["radicleCommand"] = m_radicleCommandInput->getValue();
    if (m_musicBrainzContactInput)
        obj["musicBrainzContact"] = m_musicBrainzContactInput->getValue();
    if (m_youTubeApiKeyInput)
        obj["youTubeApiKey"] = m_youTubeApiKeyInput->getValue();
    if (m_mopidyEndpointInput)
        obj["mopidyEndpoint"] = m_mopidyEndpointInput->getValue();
    if (m_mopidyDistroInput)
        obj["mopidyWslDistro"] = m_mopidyDistroInput->getValue();
    if (m_mopidyCommandInput)
        obj["mopidyCommand"] = m_mopidyCommandInput->getValue();
    obj["mopidyAutoStart"] = m_pendingMopidyAutoStart;
    if (!m_serviceToggles.empty()) {
        // Keeps the choices about services that aren't installed now (a plugin that is gone).
        nlohmann::json services = obj.contains("services") && obj.at("services").is_object()
            ? obj.at("services") : nlohmann::json::object();
        for (const ServiceToggle& toggle : m_serviceToggles)
            services[toggle.id] = toggle.pending;
        obj["services"] = std::move(services);
    }
    saveAppSettings(obj);

    std::ofstream file(getSettingsPath());
    if (file.is_open()) {
        file << obj.dump();
        file.close();
    }

    // Apply all settings instantly
    if (auto* services = app::serviceManager())
        for (const ServiceToggle& toggle : m_serviceToggles)
            services->setEnabled(toggle.id, toggle.pending);
    if (m_musicBrainzContactInput)
        if (auto* services = app::serviceManager())
            for (auto* musicBrainz : services->getServices<app::musicbrainz::MusicBrainzService>())
                musicBrainz->setContact(m_musicBrainzContactInput->getValue());

    auto *win = this->getWindowElement();
    if (!win) return;

    win->setTintColor(SPColor::fromHSL(m_pendingAeroHue, m_pendingAeroSaturation, m_pendingAeroLightness));
    win->setColorScheme(m_pendingScheme);

    SPSkin* newSkin = nullptr;
    if (m_pendingSkinType == "frutiger-aero") {
        auto* aero = new SPFrutigerAeroSkin();
        aero->setHeaderStyle(m_pendingAeroHeaderStyle);
        aero->setGlossy(m_pendingGlossy);
        aero->setButtonStyle(m_pendingButtonStyle);
        newSkin = aero;
    } else if (m_pendingSkinType == "classic") {
        newSkin = new SPClassicSkin();
        newSkin->setGlossy(m_pendingGlossy);
        newSkin->setButtonStyle(m_pendingButtonStyle);
    } else {
        // "modern" is the procedural skin; anything else is a skin.xml bundle,
        // falling back to the procedural skin if the bundle is missing.
        if (m_pendingSkinType != "modern")
            newSkin = SPAppManager::instance().createSkin(m_pendingSkinType);
        if (!newSkin) newSkin = new SPModernSkin();
        newSkin->setGlossy(m_pendingGlossy);
        newSkin->setButtonStyle(m_pendingButtonStyle);
    }
    // Hue/saturation/lightness apply to every skin (same as at startup).
    newSkin->setHue(m_pendingAeroHue);
    newSkin->setSaturation(m_pendingAeroSaturation);
    newSkin->setLightness(m_pendingAeroLightness);
    win->setSkin(newSkin);

    if (auto* a = BungalowApp::current()) {
        a->setDeveloperMode(m_pendingDeveloperMode);
        a->setFullWidthAddressBar(m_pendingFullWidthAddressBar);
    }

    auto *gc = win->createGraphics();
    win->invalidateRegion({0, 0, gc->getWidth(), gc->getHeight()});
}

// ── Standard callbacks ────────────────────────────────────────────────────────

int ConfigView::onSaveClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    saveSettings();
    return 0;
}

int ConfigView::onLightClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingScheme = SP_COLOR_SCHEME_LIGHT;
    updateModeButtons();
    this->invalidate();
    return 0;
}

int ConfigView::onDarkClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingScheme = SP_COLOR_SCHEME_DARK;
    updateModeButtons();
    this->invalidate();
    return 0;
}

int ConfigView::onGlossyClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingGlossy = !m_pendingGlossy;
    updateGlossyButton();
    this->invalidate();
    return 0;
}

int ConfigView::onBrowseDownloadsClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    std::string current = m_downloadsFolderInput
        ? std::string(m_downloadsFolderInput->getValue())
        : platform::homeDir() + "/Downloads";

    std::string chosen = platform::showFolderDialog("Choose Downloads Folder", current);
    if (!chosen.empty() && m_downloadsFolderInput)
        m_downloadsFolderInput->setValue(chosen);
    return 0;
}

void ConfigView::updateDeveloperModeButton() {
    applyToggleButton(m_developerModeButton, m_pendingDeveloperMode,
                      "Developer Mode: On", "Developer Mode: Off");
}

int ConfigView::onDeveloperModeClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingDeveloperMode = !m_pendingDeveloperMode;
    updateDeveloperModeButton();
    this->invalidate();
    return 0;
}

void ConfigView::updateFullWidthAddressBarButton() {
    applyToggleButton(m_fullWidthAddressBarButton, m_pendingFullWidthAddressBar,
                      "Full Width: On", "Full Width: Off");
}

void ConfigView::updateForceExternalLinksButton() {
    applyToggleButton(m_forceExternalLinksButton, m_pendingForceExternalLinks,
                      "Open in System Browser: On", "Open in System Browser: Off");
}

int ConfigView::onForceExternalLinksClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingForceExternalLinks = !m_pendingForceExternalLinks;
    updateForceExternalLinksButton();
    this->invalidate();
    return 0;
}

int ConfigView::onServiceClicked(SPObject* sender, SPEventArgs* /*e*/) {
    for (ServiceToggle& toggle : m_serviceToggles) {
        if (static_cast<SPObject*>(toggle.button) != sender) continue;
        toggle.pending = !toggle.pending;
        break;
    }
    updateServiceButtons();
    this->invalidate();
    return 0;
}

int ConfigView::onMopidyAutoStartClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingMopidyAutoStart = !m_pendingMopidyAutoStart;
    updateMopidyAutoStartButton();
    this->invalidate();
    return 0;
}

int ConfigView::onFullWidthAddressBarClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingFullWidthAddressBar = !m_pendingFullWidthAddressBar;
    updateFullWidthAddressBarButton();
    this->invalidate();
    return 0;
}

int ConfigView::onBrowseMusicClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    std::string current = m_musicFolderInput
        ? std::string(m_musicFolderInput->getValue())
        : platform::homeDir() + "/Music";

    std::string chosen = platform::showFolderDialog("Choose Music Folder", current);
    if (!chosen.empty() && m_musicFolderInput)
        m_musicFolderInput->setValue(chosen);
    return 0;
}

// ── Aero header style callbacks ───────────────────────────────────────────────

int ConfigView::onAeroHeaderSolidClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingAeroHeaderStyle = kAeroHeaderSolid;
    updateAeroHeaderStyleButtons();
    this->invalidate();
    return 0;
}

int ConfigView::onAeroHeaderGradientClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingAeroHeaderStyle = kAeroHeaderGradient;
    updateAeroHeaderStyleButtons();
    this->invalidate();
    return 0;
}

int ConfigView::onAeroHeaderGlossyClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingAeroHeaderStyle = kAeroHeaderGlossy;
    updateAeroHeaderStyleButtons();
    this->invalidate();
    return 0;
}

int ConfigView::onAeroHeaderAccentGlossyClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingAeroHeaderStyle = kAeroHeaderAccentGlossy;
    updateAeroHeaderStyleButtons();
    this->invalidate();
    return 0;
}

int ConfigView::onAeroHeaderDarkGlossyClicked(SPObject* /*sender*/, SPEventArgs* /*e*/) {
    m_pendingAeroHeaderStyle = kAeroHeaderDarkGlossy;
    updateAeroHeaderStyleButtons();
    this->invalidate();
    return 0;
}

} // namespace views
} // namespace space
