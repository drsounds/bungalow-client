// A complete Bungalow music catalogue plugin, built as a shared library and
// loaded from <app>/Apps or ~/Bungalow: it gets its own pages under CATALOGS
// and its hits in the search view, beside MusicBrainz. It needs only the two
// headers in bungalow/include/plugin. Also loaded by PluginTest.
//
// The catalogue is a stand-in holding one artist, release and recording.
// Searching for "offline" shows how a failure is reported.

#include "plugin/BungalowPlugin.h"
#include "plugin/PluginSupport.h"

#include <cstring>

using namespace space::com;

namespace {

bool is(const char* value, const char* expected) { return value && std::strcmp(value, expected) == 0; }

class SampleCatalogue final : public ComObject<IService, ICatalogueService> {
public:
    // IAspect
    Result BUNGALOW_CALL GetId(IString** out) override { return returnString("sample.catalogue", out); }
    Result BUNGALOW_CALL GetName(IString** out) override { return returnString("Sample Catalogue", out); }

    // IService
    Result BUNGALOW_CALL GetIconPath(IString** out) override {
        if (out) *out = nullptr;
        return kFalse;
    }
    Result BUNGALOW_CALL OnCreate() override { return kOk; }
    Result BUNGALOW_CALL OnStart() override { return kOk; }
    Result BUNGALOW_CALL OnStop() override { return kOk; }
    Result BUNGALOW_CALL OnDestroy() override { return kOk; }

    // ICatalogueService: called on a background thread.
    Result BUNGALOW_CALL SearchArtists(const char* query, ICatalogueResults* results) override {
        if (!query || !results) return kPointer;
        if (is(query, "offline")) {
            results->SetError("The sample catalogue is offline");
            return kFail;
        }
        return addArtist(results);
    }
    Result BUNGALOW_CALL SearchReleases(const char*, ICatalogueResults*) override { return kNotImpl; }
    Result BUNGALOW_CALL SearchRecordings(const char*, ICatalogueResults* results) override {
        return results ? addRecording(results) : kPointer;
    }
    Result BUNGALOW_CALL LookupArtistByIsni(const char*, ICatalogueResults*) override { return kNotImpl; }
    Result BUNGALOW_CALL LookupReleaseByUpc(const char*, ICatalogueResults*) override { return kNotImpl; }
    Result BUNGALOW_CALL LookupRecordingByIsrc(const char* isrc, ICatalogueResults* results) override {
        if (!results) return kPointer;
        return is(isrc, "SAMPLE0000001") ? addRecording(results) : kOk;
    }
    Result BUNGALOW_CALL BrowseReleasesByArtist(const char* artistId, int32_t offset, int32_t,
                                                ICatalogueResults* results) override {
        if (!results) return kPointer;
        if (!is(artistId, "a1") || offset > 0) return kOk;
        return results->AddRelease("r1", "0000000000017", "Sample Album", "Sample Artist", "2001", nullptr);
    }
    Result BUNGALOW_CALL BrowseRecordingsByRelease(const char* releaseId, int32_t offset, int32_t,
                                                   ICatalogueResults* results) override {
        if (!results) return kPointer;
        return is(releaseId, "r1") && offset <= 0 ? addRecording(results) : kOk;
    }

private:
    static Result addArtist(ICatalogueResults* results) {
        return results->AddArtist("a1", "0000000000000001", "Sample Artist");
    }
    static Result addRecording(ICatalogueResults* results) {
        const char* const credits[] = {"Sample Artist", "Guest"};
        return results->AddRecording("t1", "SAMPLE0000001", "Sample Song", "Sample Artist feat. Guest", 180000,
                                     credits, 2);
    }
};

class SampleCatalogueApplication final : public ComObject<IApplication> {
public:
    Result BUNGALOW_CALL GetId(IString** out) override { return returnString("se.bungalow.samplecatalogue", out); }
    Result BUNGALOW_CALL GetName(IString** out) override { return returnString("Sample Catalogue Plugin", out); }
    Result BUNGALOW_CALL GetVersion(IString** out) override { return returnString("1.0.0", out); }

    Result BUNGALOW_CALL OnActivate(IApplicationContext* context) override {
        if (!context) return kPointer;
        auto service = make<SampleCatalogue>();
        return context->RegisterService(service.get());
    }
    Result BUNGALOW_CALL OnDeactivate() override { return kOk; }
};

} // namespace

BUNGALOW_PLUGIN_EXPORT Result BungalowCreateApplication(uint32_t abiVersion, IApplication** out) {
    if (!out) return kPointer;
    *out = nullptr;
    if (abiVersion != kAbiVersion) return kFail;
    *out = new SampleCatalogueApplication();
    return kOk;
}
