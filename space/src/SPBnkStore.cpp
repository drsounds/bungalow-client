#include "SPBnkStore.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace space {
namespace bnk {
namespace {

// Longest file name before falling back to a hashed name; keeps paths well
// inside the Windows MAX_PATH limit.
constexpr size_t kMaxFileNameLength = 120;

uint64_t fnv1a(const std::string &text) {
	uint64_t hash = 14695981039346656037ull;
	for (unsigned char c : text) {
		hash ^= c;
		hash *= 1099511628211ull;
	}
	return hash;
}

} // namespace

// Reversible, filesystem-safe encoding: bungalow:artist:1 -> bungalow%3Aartist%3A1
// Upper case is escaped too: Windows and macOS file names ignore case.
std::string fileName(const std::string &key) {
	static const char *hex = "0123456789ABCDEF";
	std::string out;
	for (unsigned char c : key) {
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
			out.push_back(static_cast<char>(c));
		} else {
			out.push_back('%');
			out.push_back(hex[c >> 4]);
			out.push_back(hex[c & 0x0F]);
		}
	}
	if (out.size() > kMaxFileNameLength) {
		char suffix[17];
		std::snprintf(suffix, sizeof(suffix), "%016llx", static_cast<unsigned long long>(fnv1a(key)));
		out = out.substr(0, kMaxFileNameLength - 17) + "~" + suffix;
	}
	return out + ".bnk";
}

std::optional<nlohmann::json> read(const std::string &path) {
	try {
		std::ifstream file(fs::u8path(path), std::ios::binary);
		if (!file)
			return std::nullopt;
		const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)),
											  std::istreambuf_iterator<char>());
		nlohmann::json document = nlohmann::json::from_bson(bytes, true, false);
		if (!document.is_object())
			return std::nullopt;
		return document;
	} catch (const std::exception &) {
		// A corrupt file is just a cache miss.
		return std::nullopt;
	}
}

bool write(const std::string &path, const nlohmann::json &document) {
	static std::atomic<unsigned> serial{0};
	try {
		const std::vector<std::uint8_t> bytes = nlohmann::json::to_bson(document);
		const fs::path target = fs::u8path(path);
		fs::path temporary = target;
		temporary += "." + std::to_string(serial++) + ".tmp";
		std::error_code error;
		{
			std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
			if (!file)
				return false;
			file.write(reinterpret_cast<const char *>(bytes.data()),
					   static_cast<std::streamsize>(bytes.size()));
			file.close();
			if (!file) {
				fs::remove(temporary, error);
				return false;
			}
		}
		fs::rename(temporary, target, error);
		if (!error)
			return true;
		fs::remove(temporary, error);
		return false;
	} catch (const std::exception &) {
		return false;
	}
}

} // namespace bnk

void SPBnkStore::setDirectory(const std::string &directory) {
	const std::lock_guard<std::mutex> lock(m_mutex);
	m_directory = directory;
	m_values.clear();
	if (m_directory.empty())
		return;
	std::error_code error;
	fs::create_directories(fs::u8path(m_directory), error);
}

std::string SPBnkStore::pathFor(const std::string &key) const {
	if (m_directory.empty())
		return "";
	return (fs::u8path(m_directory) / fs::u8path(bnk::fileName(key))).u8string();
}

std::string SPBnkStore::filePath(const std::string &key) const {
	const std::lock_guard<std::mutex> lock(m_mutex);
	return pathFor(key);
}

std::optional<nlohmann::json> SPBnkStore::get(const std::string &key) {
	const std::lock_guard<std::mutex> lock(m_mutex);
	const auto found = m_values.find(key);
	if (found != m_values.end())
		return found->second;
	const std::string path = pathFor(key);
	if (path.empty())
		return std::nullopt;
	const auto document = bnk::read(path);
	// Hashed file names can collide; only accept the key the file was written for.
	if (!document || !document->contains("key") || !document->contains("value") ||
		document->at("key") != key)
		return std::nullopt;
	return m_values[key] = document->at("value");
}

void SPBnkStore::put(const std::string &key, const nlohmann::json &value) {
	const std::lock_guard<std::mutex> lock(m_mutex);
	const std::string path = pathFor(key);
	const auto found = m_values.find(key);
	if (found != m_values.end() && found->second == value) {
		// Unchanged: only note that it is still in use, for trim().
		if (!path.empty()) {
			std::error_code error;
			fs::last_write_time(fs::u8path(path), fs::file_time_type::clock::now(), error);
		}
		return;
	}
	m_values[key] = value;
	if (!path.empty())
		bnk::write(path, {{"key", key}, {"value", value}});
}

void SPBnkStore::remove(const std::string &key) {
	const std::lock_guard<std::mutex> lock(m_mutex);
	m_values.erase(key);
	const std::string path = pathFor(key);
	if (path.empty())
		return;
	std::error_code error;
	fs::remove(fs::u8path(path), error);
}

void SPBnkStore::trim(std::size_t maxFiles) {
	const std::lock_guard<std::mutex> lock(m_mutex);
	if (m_directory.empty())
		return;
	std::vector<std::pair<fs::file_time_type, fs::path>> files;
	std::error_code error;
	for (fs::directory_iterator it(fs::u8path(m_directory), error), end; !error && it != end;
		 it.increment(error)) {
		if (it->path().extension() != ".bnk")
			continue;
		std::error_code timeError;
		const auto written = it->last_write_time(timeError);
		if (!timeError)
			files.emplace_back(written, it->path());
	}
	if (files.size() <= maxFiles)
		return;
	std::sort(files.begin(), files.end(),
			  [](const auto &a, const auto &b) { return a.first > b.first; });
	for (std::size_t i = maxFiles; i < files.size(); ++i)
		fs::remove(files[i].second, error);
	m_values.clear();
}

} // namespace space
