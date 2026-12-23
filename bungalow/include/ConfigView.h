#ifndef CONFIGVIEW_H
#define CONFIGVIEW_H

#include "SPViewElement.h"
#include <nlohmann/json_fwd.hpp>
#include "SPColorChooser.h"
#include "SPAeroColorSlider.h"
#include "SPButtonElement.h"
#include "SPDropdownElement.h"
#include "SPInputElement.h"
#include "SPElement.h"
#include "SPVBoxElement.h"
#include "SPFrutigerAeroSkin.h"
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace std;

namespace space {
namespace service { class ServiceManager; }
namespace views {

class ConfigView : public SPViewElement {
public:
    ConfigView();
    explicit ConfigView(SPElement *parent);
    ~ConfigView() override;

    string getType() override { return "configview"; }

    bool acceptsUri(const string& uri) override;
    void navigate(const string& uri) override;
    void setVisible(bool value) override;

    static string getSettingsPath();
    /// The user's @user@instance handle that new playlists are federated
    /// under (RFC-0001): the "federatedHandle" setting, or a local default.
    static string getFederatedHandle();
    /// The "playlistHost" setting: where new playlists are kept. "" (the
    /// default) for this computer; otherwise the base URL that a git
    /// repository is made under for each, e.g. git@github.com:alice; or
    /// "rad" to publish each on Radicle.
    static string getPlaylistHost();
    /// The "radicleCommand" setting: how Radicle's tools are run. "" (the
    /// default) for WSL's default distribution on Windows and the PATH
    /// elsewhere; "native" for the PATH; "wsl" or "wsl -d <distribution>".
    static string getRadicleCommand();
    /// The "forceExternalLinks" setting: web links open in the system
    /// browser even when they could be shown in a site view.
    static bool getForceExternalLinks();
    /// The "musicBrainzContact" setting: the e-mail address or URL sent to
    /// MusicBrainz in the User-Agent, "" (the default) for none.
    static string getMusicBrainzContact();
    /// The "youTubeApiKey" setting: a YouTube Data API key to search with,
    /// "" (the default) to read YouTube's public results page instead.
    static string getYouTubeApiKey();
    /// The "mopidyEndpoint" setting: the JSON-RPC URL of the Mopidy server,
    /// "" (the default) for the one a Mopidy in WSL listens on.
    static string getMopidyEndpoint();
    /// The "mopidyWslDistro" setting: the WSL distribution Mopidy runs in,
    /// "" (the default) for WSL's default one.
    static string getMopidyWslDistro();
    /// The "mopidyCommand" setting: what starts Mopidy in WSL, "mopidy" by default.
    static string getMopidyCommand();
    /// The "mopidyAutoStart" setting: whether Mopidy is started in WSL when
    /// it is needed and doesn't answer. On by default.
    static bool getMopidyAutoStart();
    /// The "services" setting: whether the user turned each Service, by id,
    /// on or off. A Service it doesn't name keeps its default.
    static map<string, bool> getServiceChoices();
    /// Turns the Services on or off as the "services" setting says.
    static void applyServiceChoices(service::ServiceManager& services);
    void loadSettings();
    void saveSettings();

    int onSaveClicked(SPObject* sender, SPEventArgs* e);
    int onLightClicked(SPObject* sender, SPEventArgs* e);
    int onDarkClicked(SPObject* sender, SPEventArgs* e);
    int onGlossyClicked(SPObject* sender, SPEventArgs* e);
    int onBrowseDownloadsClicked(SPObject* sender, SPEventArgs* e);
    int onBrowseMusicClicked(SPObject* sender, SPEventArgs* e);
    int onDeveloperModeClicked(SPObject* sender, SPEventArgs* e);
    int onFullWidthAddressBarClicked(SPObject* sender, SPEventArgs* e);
    int onForceExternalLinksClicked(SPObject* sender, SPEventArgs* e);
    int onServiceClicked(SPObject* sender, SPEventArgs* e);
    int onMopidyAutoStartClicked(SPObject* sender, SPEventArgs* e);
    int onAppSettingClicked(SPObject* sender, SPEventArgs* e);

    // Aero header-style callbacks
    int onAeroHeaderSolidClicked(SPObject* sender, SPEventArgs* e);
    int onAeroHeaderGradientClicked(SPObject* sender, SPEventArgs* e);
    int onAeroHeaderGlossyClicked(SPObject* sender, SPEventArgs* e);
    int onAeroHeaderAccentGlossyClicked(SPObject* sender, SPEventArgs* e);
    int onAeroHeaderDarkGlossyClicked(SPObject* sender, SPEventArgs* e);

private:
    SPColorChooser*  m_colorChooser           = nullptr;
    SPButtonElement* m_saveButton             = nullptr;
    SPButtonElement* m_lightButton            = nullptr;
    SPButtonElement* m_darkButton             = nullptr;
    SPButtonElement* m_glossyButton           = nullptr;
    SPInputElement*  m_downloadsFolderInput   = nullptr;
    SPInputElement*  m_musicFolderInput       = nullptr;
    SPInputElement*  m_federatedHandleInput   = nullptr;
    SPInputElement*  m_playlistHostInput      = nullptr;
    SPInputElement*  m_radicleCommandInput    = nullptr;
    SPInputElement*  m_musicBrainzContactInput = nullptr;
    SPInputElement*  m_youTubeApiKeyInput      = nullptr;
    SPInputElement*  m_mopidyEndpointInput     = nullptr;
    SPInputElement*  m_mopidyDistroInput       = nullptr;
    SPInputElement*  m_mopidyCommandInput      = nullptr;
    SPButtonElement* m_mopidyAutoStartButton   = nullptr;
    SPButtonElement* m_browseDownloadsBtn     = nullptr;
    SPButtonElement* m_browseMusicBtn         = nullptr;
    SPButtonElement* m_developerModeButton    = nullptr;
    SPDropdownElement* m_skinDropdown         = nullptr;
    SPButtonElement* m_fullWidthAddressBarButton = nullptr;
    SPButtonElement* m_forceExternalLinksButton = nullptr;

    // Aero header style buttons
    SPButtonElement* m_aeroHeaderSolidBtn        = nullptr;
    SPButtonElement* m_aeroHeaderGradientBtn     = nullptr;
    SPButtonElement* m_aeroHeaderGlossyBtn       = nullptr;
    SPButtonElement* m_aeroHeaderAccentGlossyBtn = nullptr;
    SPButtonElement* m_aeroHeaderDarkGlossyBtn   = nullptr;

    SPDropdownElement* m_buttonStyleDropdown    = nullptr;

    // Aero colour sliders
    SPAeroColorSlider* m_hueSlider        = nullptr;
    SPAeroColorSlider* m_saturationSlider = nullptr;
    SPAeroColorSlider* m_lightnessSlider  = nullptr;

    // Aero section visibility container (hidden unless frutiger-aero skin selected)
    SPVBoxElement* m_aeroSection = nullptr;

    // One toggle per installed Service, and whether it is to be on.
    struct ServiceToggle {
        string id;
        string name;
        SPButtonElement* button = nullptr;
        bool pending = true;
    };
    vector<ServiceToggle> m_serviceToggles;
    bool m_pendingMopidyAutoStart = true;

    // One row per setting that a plugin declares in its manifest (IApplicationSettings):
    // a text field, or for a bool a toggle.
    struct AppSettingRow {
        string appId;
        string key;
        string title;
        int    type = 0; // plugin::SettingDefinition::Type
        SPInputElement*  input  = nullptr;
        SPButtonElement* toggle = nullptr;
        bool             pending = false;
    };
    vector<AppSettingRow> m_appSettings;
    void loadAppSettings();
    void saveAppSettings(nlohmann::json& root);
    void updateAppSettingButtons();

    short  m_pendingScheme             = SP_COLOR_SCHEME_LIGHT;
    bool   m_pendingGlossy             = false;
    bool   m_pendingDeveloperMode      = false;
    string m_pendingSkinType           = "frutigeraero.skin";
    bool   m_pendingFullWidthAddressBar = true;
    bool   m_pendingForceExternalLinks = false;

    // Aero-specific pending values
    float           m_pendingAeroHue         = 200.0f;
    float           m_pendingAeroSaturation  = 0.0f;
    float           m_pendingAeroLightness   = 0.50f;
    AeroHeaderStyle m_pendingAeroHeaderStyle = kAeroHeaderGlossy;

    SPButtonStyle   m_pendingButtonStyle     = kButtonAqua;

    void updateModeButtons();
    void updateGlossyButton();
    void updateDeveloperModeButton();
    void updateFullWidthAddressBarButton();
    void updateForceExternalLinksButton();
    void updateServiceButtons();
    void updateMopidyAutoStartButton();
    void updateAeroHeaderStyleButtons();
    void updateAeroSectionVisibility();
    void syncSliderContext();
};

} // namespace views
} // namespace space

#endif // CONFIGVIEW_H
