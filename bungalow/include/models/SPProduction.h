#pragma once

#include "SPModel.h"
#include "SPFileRow.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class SPDBConnection;

enum class SPProductionKind { Composition, Melody, Lyrics, Work, Project };

/// A named production entity. Relationships refer to persistent entity and file ids.
class SPProduction : public SPModel {
public:
    SPProduction(SPProductionKind kind, std::string name = {}, int64_t id = 0);

    int64_t id = 0;
    std::string name;
    SPProductionKind kind() const { return m_kind; }
    bool isPersisted() const override { return id > 0; }
    bool save(SPDBConnection& conn) override;
    bool remove(SPDBConnection& conn) override;

    static std::vector<SPProduction> findAll(SPDBConnection& conn, SPProductionKind kind);
    std::vector<SPFileRow> files(SPDBConnection& conn) const;
    void addFile(SPDBConnection& conn, int64_t fileId) const;
    void removeFile(SPDBConnection& conn, int64_t fileId) const;
    std::vector<SPProduction> projects(SPDBConnection& conn) const;
    void addToProject(SPDBConnection& conn, int64_t projectId) const;
    void removeFromProject(SPDBConnection& conn, int64_t projectId) const;

private:
    SPProductionKind m_kind;
};

class SPComposition : public SPProduction {
public:
    explicit SPComposition(std::string name = {}, int64_t id = 0)
        : SPProduction(SPProductionKind::Composition, std::move(name), id) {}
};
class SPMelody : public SPProduction {
public:
    explicit SPMelody(std::string name = {}, int64_t id = 0)
        : SPProduction(SPProductionKind::Melody, std::move(name), id) {}
};
class SPLyrics : public SPProduction {
public:
    explicit SPLyrics(std::string name = {}, int64_t id = 0)
        : SPProduction(SPProductionKind::Lyrics, std::move(name), id) {}
};
class SPWork : public SPProduction {
public:
    explicit SPWork(std::string name = {}, int64_t id = 0)
        : SPProduction(SPProductionKind::Work, std::move(name), id) {}
};
class SPProject : public SPProduction {
public:
    explicit SPProject(std::string name = {}, int64_t id = 0)
        : SPProduction(SPProductionKind::Project, std::move(name), id) {}
};
