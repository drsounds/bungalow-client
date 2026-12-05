#ifndef SP_BNK_STORE_H
#define SP_BNK_STORE_H

#include <nlohmann/json.hpp>

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace space {

/// Binary JSON files (.bnk): one BSON document per file.
namespace bnk {

/// A filesystem-safe file name for @p key, ending in .bnk.
std::string fileName(const std::string &key);

/// The document in the file at @p path (UTF-8), or nullopt when there is no
/// file or it can't be read as one.
std::optional<nlohmann::json> read(const std::string &path);

/// Replaces the file at @p path with @p document, which must be an object.
/// A crash leaves the old file or the new one, never half of one.
bool write(const std::string &path, const nlohmann::json &document);

} // namespace bnk

/**
 * A keyed store of JSON values, kept in memory and as one .bnk file per key.
 * Without a directory it lasts only as long as the process.
 *
 * Safe to call from several threads.
 */
class SPBnkStore {
public:
	SPBnkStore() = default;
	SPBnkStore(const SPBnkStore &) = delete;
	SPBnkStore &operator=(const SPBnkStore &) = delete;

	/// Directory (UTF-8) for the files, created if missing; empty disables
	/// persistence. Forgets what was in memory.
	void setDirectory(const std::string &directory);

	std::optional<nlohmann::json> get(const std::string &key);
	void put(const std::string &key, const nlohmann::json &value);
	void remove(const std::string &key);

	/// Deletes the least recently written files beyond @p maxFiles.
	void trim(std::size_t maxFiles);

	/// Path of the file for @p key, "" without a directory.
	std::string filePath(const std::string &key) const;

private:
	std::string pathFor(const std::string &key) const; // m_mutex held

	mutable std::mutex m_mutex;
	std::string m_directory;
	std::map<std::string, nlohmann::json> m_values;
};

} // namespace space

#endif // SP_BNK_STORE_H
