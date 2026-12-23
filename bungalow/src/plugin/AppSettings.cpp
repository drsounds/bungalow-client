#include "plugin/AppSettings.h"

#include <fstream>
#include <set>
#include <sstream>

namespace space {
namespace plugin {

using namespace com;
using nlohmann::json;

std::mutex AppSettingsStore::s_mutex;

// ── Manifest ─────────────────────────────────────────────────────────────────

namespace {

bool parseType(const std::string& name, SettingDefinition::Type& type) {
    if (name.empty() || name == "string") type = SettingDefinition::Type::String;
    else if (name == "secret") type = SettingDefinition::Type::Secret;
    else if (name == "int") type = SettingDefinition::Type::Int;
    else if (name == "bool") type = SettingDefinition::Type::Bool;
    else return false;
    return true;
}

bool fits(SettingDefinition::Type type, const json& value) {
    switch (type) {
        case SettingDefinition::Type::String:
        case SettingDefinition::Type::Secret: return value.is_string();
        case SettingDefinition::Type::Int:    return value.is_number_integer();
        case SettingDefinition::Type::Bool:   return value.is_boolean();
    }
    return false;
}

std::string readFile(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in.is_open()) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

json readObject(const std::filesystem::path& file) {
    const json parsed = json::parse(readFile(file), nullptr, false);
    return parsed.is_object() ? parsed : json::object();
}

} // namespace

bool AppManifest::parse(const std::string& text, AppManifest& out) {
    const json root = json::parse(text, nullptr, false);
    if (!root.is_object()) return false;

    out.settings.clear();
    const auto list = root.find("settings");
    if (list == root.end() || !list->is_array()) return true;

    std::set<std::string> seen;
    for (const json& item : *list) {
        if (!item.is_object()) continue;
        SettingDefinition definition;
        definition.key = item.value("key", std::string());
        if (definition.key.empty() || !seen.insert(definition.key).second) continue;
        if (!parseType(item.value("type", std::string()), definition.type)) continue;
        definition.title = item.value("title", definition.key);
        definition.description = item.value("description", std::string());
        const auto fallback = item.find("default");
        if (fallback != item.end() && fits(definition.type, *fallback)) definition.defaultValue = *fallback;
        out.settings.push_back(std::move(definition));
    }
    return true;
}

bool AppManifest::loadBeside(const std::filesystem::path& pluginFile, AppManifest& out) {
    if (pluginFile.empty()) return false;
    std::filesystem::path file = pluginFile;
    file.replace_extension(".json");
    const std::string text = readFile(file);
    return !text.empty() && parse(text, out);
}

// ── Store ────────────────────────────────────────────────────────────────────

json AppSettingsStore::get(const std::string& appId, const std::string& key) const {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (m_file.empty()) return nullptr;
    const json root = readObject(m_file);
    const auto apps = root.find("apps");
    if (apps == root.end() || !apps->is_object()) return nullptr;
    const auto app = apps->find(appId);
    if (app == apps->end() || !app->is_object()) return nullptr;
    const auto value = app->find(key);
    return value == app->end() ? json(nullptr) : *value;
}

bool AppSettingsStore::set(const std::string& appId, const std::string& key, const json& value) const {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (m_file.empty()) return false;
    json root = readObject(m_file);
    json& apps = root["apps"];
    if (!apps.is_object()) apps = json::object();
    json& app = apps[appId];
    if (!app.is_object()) app = json::object();
    app[key] = value;

    std::ofstream out(m_file, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out << root.dump();
    return out.good();
}

bool AppSettingsStore::reset(const std::string& appId, const std::string& key) const {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (m_file.empty()) return false;
    json root = readObject(m_file);
    const auto apps = root.find("apps");
    if (apps == root.end() || !apps->is_object()) return true;
    const auto app = apps->find(appId);
    if (app == apps->end() || !app->is_object()) return true;
    app->erase(key);

    std::ofstream out(m_file, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out << root.dump();
    return out.good();
}

// ── AppSettings ──────────────────────────────────────────────────────────────

const SettingDefinition* AppSettings::definition(const std::string& key) const {
    for (const SettingDefinition& d : m_definitions)
        if (d.key == key) return &d;
    return nullptr;
}

json AppSettings::value(const std::string& key) const {
    const SettingDefinition* d = definition(key);
    if (!d) return nullptr;
    json stored = m_store.get(m_appId, key);
    if (!stored.is_null() && fits(d->type, stored)) return stored;
    return d->defaultValue;
}

Result AppSettings::GetString(const char* key, IString** out) {
    if (!key || !out) return kPointer;
    *out = nullptr;
    const SettingDefinition* d = definition(key);
    if (!d || (d->type != SettingDefinition::Type::String && d->type != SettingDefinition::Type::Secret))
        return kInvalidArg;
    const json v = value(key);
    if (v.is_null()) {
        returnString("", out);
        return kFalse;
    }
    return returnString(v.get<std::string>(), out);
}

Result AppSettings::GetInt(const char* key, int32_t* out) {
    if (!key || !out) return kPointer;
    *out = 0;
    const SettingDefinition* d = definition(key);
    if (!d || d->type != SettingDefinition::Type::Int) return kInvalidArg;
    const json v = value(key);
    if (v.is_null()) return kFalse;
    *out = static_cast<int32_t>(v.get<std::int64_t>());
    return kOk;
}

Result AppSettings::GetBool(const char* key, int32_t* out) {
    if (!key || !out) return kPointer;
    *out = 0;
    const SettingDefinition* d = definition(key);
    if (!d || d->type != SettingDefinition::Type::Bool) return kInvalidArg;
    const json v = value(key);
    if (v.is_null()) return kFalse;
    *out = v.get<bool>() ? 1 : 0;
    return kOk;
}

} // namespace plugin
} // namespace space
