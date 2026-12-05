#include "Database.h"
#include "models/SPComposition.h"
#include "models/SPMelody.h"
#include "models/SPLyrics.h"
#include "models/SPWork.h"
#include "models/SPProject.h"
#include "models/SPDBConnection.h"

#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
int failures = 0;
void expect(bool value, const char* message) {
    if (!value) {
        std::cerr << message << '\n';
        ++failures;
    }
}
template<typename F> void expectFailure(F action, const char* message) {
    try { action(); }
    catch (const std::exception&) { return; }
    expect(false, message);
}
}

int main() {
    const auto path = std::filesystem::temp_directory_path() / "bungalow-production-test.db";
    std::filesystem::remove(path);
    sqlite3* oldDb = nullptr;
    if (sqlite3_open(path.u8string().c_str(), &oldDb) != SQLITE_OK ||
        sqlite3_exec(oldDb, "CREATE TABLE artists (isni TEXT PRIMARY KEY, name TEXT NOT NULL);"
                            "INSERT INTO artists VALUES ('existing', 'Existing');",
                     nullptr, nullptr, nullptr) != SQLITE_OK) {
        std::cerr << "Could not create existing database fixture\n";
        if (oldDb) sqlite3_close(oldDb);
        return 1;
    }
    sqlite3_close(oldDb);
    int64_t compositionId = 0;
    int64_t projectId = 0;
    {
        Database db(path.u8string());
        SPDBConnection conn(db);
        expect(db.getArtist("existing").name == "Existing", "Migration preserves existing library data");
        SPComposition composition("Composition");
        SPMelody melody("Melody");
        SPLyrics lyrics("Lyrics");
        SPWork work("Work");
        SPProject project("Project"), otherProject("Other");
        composition.save(conn); melody.save(conn); lyrics.save(conn); work.save(conn);
        project.save(conn); otherProject.save(conn);
        compositionId = composition.id;
        projectId = project.id;

        SPFileRow midi((std::filesystem::temp_directory_path() / "song.MID").u8string());
        SPFileRow text((std::filesystem::temp_directory_path() / "words.txt").u8string());
        SPFileRow session((std::filesystem::temp_directory_path() / "session.flp").u8string());
        SPFileRow lmms((std::filesystem::temp_directory_path() / "session.lmms").u8string());
        SPFileRow zip((std::filesystem::temp_directory_path() / "session.zip").u8string());
        SPFileRow relative("relative.mid");
        midi.save(conn); text.save(conn); session.save(conn); lmms.save(conn); zip.save(conn); relative.save(conn);
        SPFileRow duplicate(midi.path);
        expect(duplicate.save(conn) && duplicate.id == midi.id, "Existing files retain the correct id after another insert");

        composition.addFile(conn, midi.id);
        melody.addFile(conn, midi.id);
        lyrics.addFile(conn, text.id);
        project.addFile(conn, session.id);
        project.addFile(conn, lmms.id);
        project.addFile(conn, zip.id);
        expect(project.files(conn).size() == 3, "All project session file types can be attached");
        project.removeFile(conn, lmms.id);
        expect(project.files(conn).size() == 2, "Unlinking one file preserves the other file links");
        composition.addFile(conn, midi.id);
        expect(composition.files(conn).size() == 1, "Duplicate file links are not created");
        expectFailure([&] { lyrics.addFile(conn, midi.id); }, "Incorrect file types must be rejected");
        expectFailure([&] { work.addFile(conn, midi.id); }, "Works cannot have file links");
        expectFailure([&] { composition.addFile(conn, 999999); }, "Missing files must be rejected");
        expectFailure([&] { composition.addFile(conn, relative.id); }, "Relative paths must be rejected");
        expectFailure([&] { melody.addToProject(conn, 999999); }, "Missing projects must be rejected");

        composition.addToProject(conn, project.id);
        composition.addToProject(conn, otherProject.id);
        melody.addToProject(conn, project.id);
        lyrics.addToProject(conn, project.id);
        work.addToProject(conn, project.id);
        expect(composition.projects(conn).size() == 2, "Items can belong to multiple projects");
        expectFailure([&] { project.addToProject(conn, otherProject.id); }, "Projects cannot be assigned to projects");
    }
    {
        Database db(path.u8string());
        SPDBConnection conn(db);
        auto compositions = SPProduction::findAll(conn, SPProductionKind::Composition);
        expect(compositions.size() == 1 && compositions[0].id == compositionId, "Entities persist after reopening");
        if (!compositions.empty()) {
            expect(compositions[0].files(conn).size() == 1, "File links persist after reopening");
            expect(compositions[0].projects(conn).size() == 2, "Project links persist after reopening");
            compositions[0].removeFromProject(conn, projectId);
            expect(compositions[0].projects(conn).size() == 1, "Unlinking preserves other project assignments");
        }
        SPProject project("Project", projectId);
        project.remove(conn);
        auto melodies = SPProduction::findAll(conn, SPProductionKind::Melody);
        expect(melodies.size() == 1 && melodies[0].projects(conn).empty(), "Deleting a project removes links but preserves items");
        expect(!melodies.empty() && melodies[0].files(conn).size() == 1, "Deleting a project preserves item file links");
        expect(SPFileRow::findAll(conn).size() == 6, "Deleting a project preserves files");
        if (!compositions.empty()) {
            auto files = compositions[0].files(conn);
            compositions[0].remove(conn);
            expect(!files.empty() && SPFileRow::find(conn, files[0].id).has_value(), "Deleting an item preserves shared files");
            if (!files.empty()) {
                files[0].remove(conn);
                expect(!melodies.empty() && melodies[0].files(conn).empty(), "Deleting a file removes all its production links");
            }
        }
    }
    std::filesystem::remove(path);
    return failures ? 1 : 0;
}
