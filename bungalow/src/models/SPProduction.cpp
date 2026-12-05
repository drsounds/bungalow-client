#include "models/SPProduction.h"
#include "models/SPDBConnection.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {

using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

const char* table(SPProductionKind kind) {
    switch (kind) {
    case SPProductionKind::Composition: return "compositions";
    case SPProductionKind::Melody: return "melodies";
    case SPProductionKind::Lyrics: return "lyrics";
    case SPProductionKind::Work: return "works";
    case SPProductionKind::Project: return "projects";
    }
    throw std::invalid_argument("Unknown production entity kind");
}

const char* fileTable(SPProductionKind kind) {
    switch (kind) {
    case SPProductionKind::Composition: return "composition_files";
    case SPProductionKind::Melody: return "melody_files";
    case SPProductionKind::Lyrics: return "lyrics_files";
    case SPProductionKind::Project: return "project_files";
    case SPProductionKind::Work: break;
    }
    throw std::invalid_argument("Works do not have file attachments");
}

const char* projectTable(SPProductionKind kind) {
    switch (kind) {
    case SPProductionKind::Composition: return "project_compositions";
    case SPProductionKind::Melody: return "project_melodies";
    case SPProductionKind::Lyrics: return "project_lyrics";
    case SPProductionKind::Work: return "project_works";
    case SPProductionKind::Project: break;
    }
    throw std::invalid_argument("Projects cannot be assigned to projects");
}

Statement prepare(SPDBConnection& conn, const std::string& sql) {
    return Statement(conn.prepare(sql.c_str()), sqlite3_finalize);
}

void done(SPDBConnection& conn, sqlite3_stmt* stmt) {
    if (sqlite3_step(stmt) != SQLITE_DONE)
        throw std::runtime_error(std::string("Production database error: ") + sqlite3_errmsg(conn.handle()));
}

void requireId(int64_t id) {
    if (id <= 0) throw std::invalid_argument("Production relationship requires a persistent id");
}

std::string text(sqlite3_stmt* stmt, int column) {
    const auto* value = sqlite3_column_text(stmt, column);
    return value ? reinterpret_cast<const char*>(value) : "";
}

void validateFile(SPProductionKind kind, const SPFileRow& file) {
    const auto path = std::filesystem::u8path(file.path);
    std::string ext = path.extension().u8string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool valid = (kind == SPProductionKind::Composition || kind == SPProductionKind::Melody)
        ? ext == ".mid"
        : kind == SPProductionKind::Lyrics ? ext == ".txt"
        : kind == SPProductionKind::Project && (ext == ".flp" || ext == ".lmms" || ext == ".zip");
    if (!path.is_absolute() || !valid)
        throw std::invalid_argument("File must be a local absolute path with an extension supported by this entity");
}

} // namespace

SPProduction::SPProduction(SPProductionKind kind, std::string name, int64_t id)
    : id(id), name(std::move(name)), m_kind(kind) {}

bool SPProduction::save(SPDBConnection& conn) {
    if (name.find_first_not_of(" \t\r\n") == std::string::npos)
        throw std::invalid_argument("Production entity name cannot be empty");
    const std::string sql = isPersisted()
        ? std::string("UPDATE ") + table(kind()) + " SET name = ? WHERE id = ?"
        : std::string("INSERT INTO ") + table(kind()) + " (name) VALUES (?)";
    auto stmt = prepare(conn, sql);
    sqlite3_bind_text(stmt.get(), 1, name.c_str(), -1, SQLITE_TRANSIENT);
    if (isPersisted()) sqlite3_bind_int64(stmt.get(), 2, id);
    done(conn, stmt.get());
    if (sqlite3_changes(conn.handle()) != 1)
        throw std::runtime_error("Production entity no longer exists");
    if (!isPersisted()) id = sqlite3_last_insert_rowid(conn.handle());
    return true;
}

bool SPProduction::remove(SPDBConnection& conn) {
    requireId(id);
    auto stmt = prepare(conn, std::string("DELETE FROM ") + table(kind()) + " WHERE id = ?");
    sqlite3_bind_int64(stmt.get(), 1, id);
    done(conn, stmt.get());
    if (sqlite3_changes(conn.handle()) != 1)
        throw std::runtime_error("Production entity no longer exists");
    id = 0;
    return true;
}

std::vector<SPProduction> SPProduction::findAll(SPDBConnection& conn, SPProductionKind kind) {
    auto stmt = prepare(conn, std::string("SELECT id, name FROM ") + table(kind) + " ORDER BY name COLLATE NOCASE, id");
    std::vector<SPProduction> rows;
    int rc;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW)
        rows.emplace_back(kind, text(stmt.get(), 1), sqlite3_column_int64(stmt.get(), 0));
    if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(conn.handle()));
    return rows;
}

std::vector<SPFileRow> SPProduction::files(SPDBConnection& conn) const {
    requireId(id);
    auto stmt = prepare(conn, std::string("SELECT f.id, f.path FROM files f JOIN ") + fileTable(kind()) +
                               " r ON r.file_id = f.id WHERE r.entity_id = ? ORDER BY f.path");
    sqlite3_bind_int64(stmt.get(), 1, id);
    std::vector<SPFileRow> rows;
    int rc;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW)
        rows.emplace_back(sqlite3_column_int64(stmt.get(), 0), text(stmt.get(), 1));
    if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(conn.handle()));
    return rows;
}

void SPProduction::addFile(SPDBConnection& conn, int64_t fileId) const {
    requireId(id);
    requireId(fileId);
    const auto file = SPFileRow::find(conn, fileId);
    if (!file) throw std::invalid_argument("File does not exist in the database");
    validateFile(kind(), *file);
    auto stmt = prepare(conn, std::string("INSERT OR IGNORE INTO ") + fileTable(kind()) + " (entity_id, file_id) VALUES (?, ?)");
    sqlite3_bind_int64(stmt.get(), 1, id);
    sqlite3_bind_int64(stmt.get(), 2, fileId);
    done(conn, stmt.get());
}

void SPProduction::removeFile(SPDBConnection& conn, int64_t fileId) const {
    requireId(id);
    requireId(fileId);
    auto stmt = prepare(conn, std::string("DELETE FROM ") + fileTable(kind()) + " WHERE entity_id = ? AND file_id = ?");
    sqlite3_bind_int64(stmt.get(), 1, id);
    sqlite3_bind_int64(stmt.get(), 2, fileId);
    done(conn, stmt.get());
}

std::vector<SPProduction> SPProduction::projects(SPDBConnection& conn) const {
    requireId(id);
    auto stmt = prepare(conn, std::string("SELECT p.id, p.name FROM projects p JOIN ") + projectTable(kind()) +
                               " r ON r.project_id = p.id WHERE r.entity_id = ? ORDER BY p.name COLLATE NOCASE, p.id");
    sqlite3_bind_int64(stmt.get(), 1, id);
    std::vector<SPProduction> rows;
    int rc;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW)
        rows.emplace_back(SPProductionKind::Project, text(stmt.get(), 1), sqlite3_column_int64(stmt.get(), 0));
    if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(conn.handle()));
    return rows;
}

void SPProduction::addToProject(SPDBConnection& conn, int64_t projectId) const {
    requireId(id);
    requireId(projectId);
    auto stmt = prepare(conn, std::string("INSERT OR IGNORE INTO ") + projectTable(kind()) + " (project_id, entity_id) VALUES (?, ?)");
    sqlite3_bind_int64(stmt.get(), 1, projectId);
    sqlite3_bind_int64(stmt.get(), 2, id);
    done(conn, stmt.get());
}

void SPProduction::removeFromProject(SPDBConnection& conn, int64_t projectId) const {
    requireId(id);
    requireId(projectId);
    auto stmt = prepare(conn, std::string("DELETE FROM ") + projectTable(kind()) + " WHERE project_id = ? AND entity_id = ?");
    sqlite3_bind_int64(stmt.get(), 1, projectId);
    sqlite3_bind_int64(stmt.get(), 2, id);
    done(conn, stmt.get());
}
