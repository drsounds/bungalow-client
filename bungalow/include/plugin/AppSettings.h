#pragma once

#include "plugin/PluginSupport.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace space {
namespace plugin {

/// One setting a plugin declares in its manifest (see IApplicationSettings).
struct SettingDefinition {
    enum class Type { String, Secret, Int, Bool };

    std::string    key;
    std::string    title;       ///< Shown to the user; the key when the manifest has none.
    std::string    description; ///< May be empty.
    Type           type = Type::String;
    nlohmann::json defaultValue; ///< null when there is none.
};

/// What a plugin's manifest declares. Only "settings" is read so far; the
/// plugin's id, name and version still come from its IApplication.
struct AppManifest {
    std::vector<SettingDefinition> settings;

    /// Parses manifest text. Entries without a key, with a repeated key or an
    /// unknown type are skipped; false when `text` is not a JSON object.
    static bool parse(const std::string& text, AppManifest& out);
    /// The manifest beside a plugin file: foo.dll -> foo.json. False when there is none or it
    /// does not parse.
    static bool loadBeside(const std::filesystem::path& pluginFile, AppManifest& out);
};

/// Where the user's values are kept: the host's settings.json, under
/// "apps" -> <plugin id> -> <key>. Every call reads and writes the file, so
/// values saved by the settings view are seen at once, by every reader.
class AppSettingsStore {
public:
    explicit AppSettingsStore(std::filesystem::path file) : m_file(std::move(file)) {}

    /// The stored value, or null when the user has set none.
    nlohmann::json get(const std::string& appId, const std::string& key) const;
    /// Stores `value`, keeping everything else in the file. False when the file cannot be written.
    bool set(const std::string& appId, const std::string& key, const nlohmann::json& value) const;
    /// Forgets the stored value, so the default applies again.
    bool reset(const std::string& appId, const std::string& key) const;

    const std::filesystem::path& file() const { return m_file; }

private:
    std::filesystem::path m_file;
    static std::mutex     s_mutex; // one writer at a time, across stores of the same file
};

/// The host's IApplicationSettings for one plugin. Holds its own copies of the
/// manifest and the store location, so a plugin may keep it for as long as it
/// likes.
class AppSettings final : public com::ComObject<com::IApplicationSettings> {
public:
    AppSettings(std::string appId, std::vector<SettingDefinition> definitions, AppSettingsStore store)
        : m_appId(std::move(appId)), m_definitions(std::move(definitions)), m_store(std::move(store)) {}

    com::Result BUNGALOW_CALL GetString(const char* key, com::IString** out) override;
    com::Result BUNGALOW_CALL GetInt(const char* key, int32_t* out) override;
    com::Result BUNGALOW_CALL GetBool(const char* key, int32_t* out) override;

    /// The effective value of `key`: what the user set when it has the right
    /// type, else the default, else null. Null too for an unknown key.
    nlohmann::json value(const std::string& key) const;
    const SettingDefinition* definition(const std::string& key) const;

    const std::string&                    appId() const { return m_appId; }
    const std::vector<SettingDefinition>& definitions() const { return m_definitions; }
    const AppSettingsStore&               store() const { return m_store; }

private:
    std::string                    m_appId;
    std::vector<SettingDefinition> m_definitions;
    AppSettingsStore               m_store;
};

} // namespace plugin
} // namespace space
