cmake_minimum_required(VERSION 3.16)

if(CMAKE_HOST_WIN32)
    set(VCPKG_TARGET_TRIPLET "x64-windows-static-md" CACHE STRING "vcpkg target triplet")
endif()

# Must be decided before project(), which runs the vcpkg manifest install.
option(BUNGALOW_ENABLE_CEF "Run local HTML5 app bundles in Chromium Embedded Framework (wtl backend only)" OFF)
if(BUNGALOW_ENABLE_CEF)
    list(APPEND VCPKG_MANIFEST_FEATURES "cef")
endif()
option(BUNGALOW_ENABLE_SWIMMING "Run \"AppType\": \"Swimming\" React app bundles natively with the swimming library" ON)
if(BUNGALOW_ENABLE_SWIMMING)
    list(APPEND VCPKG_MANIFEST_FEATURES "swimming")
endif()

option(BUNGALOW_ENABLE_PYTHON "Embed Python (pybind11) so plugins can also be written in Python" ON)
if(BUNGALOW_ENABLE_PYTHON)
    list(APPEND VCPKG_MANIFEST_FEATURES "python")
endif()

option(BUNGALOW_ENABLE_GIT "Host playlists in git repositories (libgit2): GitPlaylistService and its per-host subclasses" ON)
if(BUNGALOW_ENABLE_GIT)
    list(APPEND VCPKG_MANIFEST_FEATURES "git")
endif()

# MSVC debug information comes from CMAKE_MSVC_DEBUG_INFORMATION_FORMAT rather
# than /Zi in the flags, so the compiler cache below can switch it to /Z7.
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()

project(BungalowNative LANGUAGES C CXX)
include(CTest)

# Compiler cache: ccache (or sccache) wraps every compile when one is on the
# PATH, so a file whose preprocessed source and flags were seen before (another
# branch, a clean build directory) is taken from the cache.
option(BUNGALOW_USE_CCACHE "Cache compiler output with ccache or sccache when one is installed" ON)
if(BUNGALOW_USE_CCACHE)
    find_program(BUNGALOW_CCACHE_PROGRAM NAMES ccache sccache DOC "Compiler cache used as compiler launcher")
    if(BUNGALOW_CCACHE_PROGRAM)
        message(STATUS "Compiler cache: ${BUNGALOW_CCACHE_PROGRAM}")
        set(CMAKE_C_COMPILER_LAUNCHER "${BUNGALOW_CCACHE_PROGRAM}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${BUNGALOW_CCACHE_PROGRAM}")
        if(MSVC)
            # The cache cannot store objects whose debug information goes to
            # a shared PDB (/Zi): embed it in the objects instead (/Z7). Build
            # directories configured before CMP0141 still carry /Zi in their
            # cached flags, so it is taken out here.
            set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
            foreach(flags_var IN ITEMS
                    CMAKE_C_FLAGS_DEBUG CMAKE_CXX_FLAGS_DEBUG
                    CMAKE_C_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_RELWITHDEBINFO)
                string(REGEX REPLACE "(^| )/Z[iI7]( |$)" " " ${flags_var} "${${flags_var}}")
            endforeach()
        endif()
    endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(BUNGALOW_UI_BACKEND "wxwidgets" CACHE STRING "UI backend: wxwidgets, win32, or wtl")
set_property(CACHE BUNGALOW_UI_BACKEND PROPERTY STRINGS wxwidgets win32 wtl)
string(TOLOWER "${BUNGALOW_UI_BACKEND}" BUNGALOW_UI_BACKEND)
if(NOT BUNGALOW_UI_BACKEND MATCHES "^(wxwidgets|win32|wtl)$")
    message(FATAL_ERROR "BUNGALOW_UI_BACKEND must be wxwidgets, win32, or wtl")
endif()
if(NOT BUNGALOW_UI_BACKEND STREQUAL "wxwidgets" AND NOT WIN32)
    message(FATAL_ERROR "The ${BUNGALOW_UI_BACKEND} backend is only supported on Windows")
endif()

# space, swimming and the Windows platform layer are libraries of their own,
# each compiled once and linked by the client, the swimming viewer and the
# tests. As shared libraries (DLLs next to the executables) a change in one of
# them relinks only that library, and a change in the client never touches
# them. The wxwidgets backend keeps them static: Space calls back into its
# player canvas, which lives in the client.
if(WIN32 AND NOT BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    set(BUNGALOW_SHARED_LIBS_DEFAULT ON)
else()
    set(BUNGALOW_SHARED_LIBS_DEFAULT OFF)
endif()
option(BUNGALOW_SHARED_LIBS "Build space, swimming and the Windows platform layer as shared libraries (DLLs)" ${BUNGALOW_SHARED_LIBS_DEFAULT})
if(BUNGALOW_SHARED_LIBS AND BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    message(FATAL_ERROR "BUNGALOW_SHARED_LIBS is not supported with the wxwidgets backend")
endif()
if(BUNGALOW_SHARED_LIBS)
    set(BUNGALOW_LIBRARY_TYPE SHARED)
else()
    set(BUNGALOW_LIBRARY_TYPE STATIC)
endif()
set(SWIMMING_SHARED ${BUNGALOW_SHARED_LIBS})
# Executables and DLLs side by side, where Windows looks for the DLLs.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

find_package(nlohmann_json CONFIG REQUIRED)
find_package(Lua REQUIRED)
find_package(PNG REQUIRED)
if(WIN32)
    find_package(NanoSVG CONFIG REQUIRED) # rasterises the sidebar's SVG icons
endif()
find_package(EXPAT 2.2.8 REQUIRED)

if(BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    # net provides wxWebRequest, which WxWidgetsGraphicsContext::request uses.
    find_package(wxWidgets REQUIRED COMPONENTS core base xml net webview)
endif()

if(BUNGALOW_ENABLE_PYTHON)
    find_package(Python3 COMPONENTS Development REQUIRED)
    find_package(pybind11 CONFIG REQUIRED)
endif()

# Playlists in git repositories. Everything that hosts them links this; the
# sources compile to nothing without BUNGALOW_GIT.
if(BUNGALOW_ENABLE_GIT)
    find_package(libgit2 CONFIG REQUIRED)
    add_library(bungalow-git INTERFACE)
    target_compile_definitions(bungalow-git INTERFACE BUNGALOW_GIT)
    target_link_libraries(bungalow-git INTERFACE libgit2::libgit2package)
endif()

if(BUNGALOW_ENABLE_SWIMMING)
    add_subdirectory(swimming)
    option(BUNGALOW_BUILD_SWIMMING_VIEWER "Build the swimming viewer, which runs a swimming app in a window of the selected UI backend" ON)
endif()

# elua stays a static library: it is two C files, and linked into Space it
# keeps a single copy of Lua in the process.
add_library(elua STATIC
    elua/src/cstr.c
    elua/src/elua.c)
target_include_directories(elua PUBLIC
    elua/include
    ${LUA_INCLUDE_DIR})
target_link_libraries(elua PUBLIC ${LUA_LIBRARIES})

file(GLOB SPACE_SOURCES CONFIGURE_DEPENDS "space/src/*.cpp" "space/src/*.h")
if(NOT BUNGALOW_ENABLE_SWIMMING)
    list(FILTER SPACE_SOURCES EXCLUDE REGEX "/SPSwimmingAppElement\\.cpp$")
endif()
file(GLOB BUNGALOW_SOURCES CONFIGURE_DEPENDS "bungalow/src/*.cpp")
file(GLOB SPACE_HEADERS CONFIGURE_DEPENDS "space/include/*.h")
file(GLOB BUNGALOW_HEADERS CONFIGURE_DEPENDS "bungalow/include/*.h")
# The client architecture, one directory per package: aspect, feature,
# concept, search, navigation, playlist, service, ui and web, plus the
# built-in contributions in app, the ORM models and the table data sources.
set(BUNGALOW_PACKAGES aspect app concept datasource feature models navigation playlist plugin search service ui web)
set(BUNGALOW_PACKAGE_SOURCES)
set(BUNGALOW_PACKAGE_HEADERS)
foreach(package IN LISTS BUNGALOW_PACKAGES)
    file(GLOB_RECURSE package_sources CONFIGURE_DEPENDS "bungalow/src/${package}/*.cpp")
    file(GLOB_RECURSE package_headers CONFIGURE_DEPENDS "bungalow/include/${package}/*.h")
    list(APPEND BUNGALOW_PACKAGE_SOURCES ${package_sources})
    list(APPEND BUNGALOW_PACKAGE_HEADERS ${package_headers})
endforeach()
if(BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    list(FILTER BUNGALOW_SOURCES EXCLUDE REGEX "/main\\.cpp$")
    list(APPEND BUNGALOW_SOURCES ${BUNGALOW_PACKAGE_SOURCES})
    list(APPEND BUNGALOW_HEADERS ${BUNGALOW_PACKAGE_HEADERS})
else()
    set(BUNGALOW_SOURCES)
    set(BUNGALOW_HEADERS)
    if(BUNGALOW_UI_BACKEND STREQUAL "wtl")
        find_package(SQLite3 REQUIRED)
        file(GLOB_RECURSE BUNGALOW_SOURCES CONFIGURE_DEPENDS "bungalow/src/*.cpp")
        file(GLOB_RECURSE BUNGALOW_HEADERS CONFIGURE_DEPENDS "bungalow/include/*.h")
        list(FILTER BUNGALOW_SOURCES EXCLUDE REGEX "/main\\.cpp$")
    endif()
endif()

if(BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    file(GLOB_RECURSE BACKEND_SOURCES CONFIGURE_DEPENDS
        "wxwidgets/src/*.cpp"
        "wxwidgets/app/src/*.cpp")
    file(GLOB_RECURSE BACKEND_HEADERS CONFIGURE_DEPENDS
        "wxwidgets/include/*.h"
        "wxwidgets/app/include/*.h")
    set(PLATFORM_LIBRARIES ${wxWidgets_LIBRARIES})
    if(NOT BUNGALOW_ENABLE_SWIMMING)
        list(FILTER BACKEND_SOURCES EXCLUDE REGEX "/SwimmingScheduler\\.cpp$")
    endif()
else()
    file(GLOB BACKEND_HEADERS CONFIGURE_DEPENDS "windows/include/*.h")
    # The platform layer that does not depend on the client: the bungalow-win32
    # library below. The rest of windows/ is built into the client.
    set(WIN32_PLATFORM_SOURCES
        windows/src/Win32DragDrop.cpp
        windows/src/Win32GraphicsContext.cpp)
    if(BUNGALOW_ENABLE_SWIMMING)
        list(APPEND WIN32_PLATFORM_SOURCES windows/src/SwimmingScheduler.cpp)
    endif()
    set(BACKEND_SOURCES
        windows/src/NativeApplication.cpp)
    if(BUNGALOW_UI_BACKEND STREQUAL "wtl")
        find_path(WTL_INCLUDE_DIR atlapp.h DOC "Directory containing the WTL headers")
        if(NOT WTL_INCLUDE_DIR)
            message(FATAL_ERROR "WTL was not found. Set WTL_INCLUDE_DIR to its include directory.")
        endif()
        list(APPEND WIN32_PLATFORM_SOURCES
            windows/src/WinAudio.cpp
            windows/src/WinHttpClient.cpp
            windows/src/SPMusicVisualizerElement.cpp
            windows/src/UiDispatcher.cpp
            windows/src/WslMopidyHost.cpp)
        list(APPEND BACKEND_SOURCES
            windows/src/wtl_main.cpp
            windows/src/BungalowApp.cpp
            windows/src/SiteView.cpp
            windows/src/FaviconCache.cpp
            windows/src/DownloadManager.cpp
            windows/src/PlatformUi.cpp
            windows/src/SPPlayerCanvasElement.cpp
            wxwidgets/app/src/AppView.cpp
            wxwidgets/app/src/LibraryView.cpp
            wxwidgets/app/src/LocalFilesView.cpp
            wxwidgets/app/src/PlayQueueView.cpp
            wxwidgets/app/src/SPAppView.cpp)
        file(GLOB WTL_SHARED_HEADERS CONFIGURE_DEPENDS "wxwidgets/app/include/*.h")
        list(APPEND BACKEND_HEADERS ${WTL_SHARED_HEADERS})
    else()
        list(APPEND BACKEND_SOURCES windows/src/main.cpp)
    endif()
    set(WIN32_PLATFORM_LIBRARIES winhttp msimg32 comctl32 gdi32 gdiplus user32 ole32 shell32 comdlg32 NanoSVG::nanosvg NanoSVG::nanosvgrast)
    if(BUNGALOW_UI_BACKEND STREQUAL "wtl")
        list(APPEND WIN32_PLATFORM_LIBRARIES winmm mfplay mfplat mf propsys)
    endif()
    set(PLATFORM_LIBRARIES ${WIN32_PLATFORM_LIBRARIES})
    if(BUNGALOW_UI_BACKEND STREQUAL "wtl")
        list(APPEND PLATFORM_LIBRARIES SQLite3::SQLite3)
    endif()
endif()

if(WIN32)
    list(APPEND PLATFORM_LIBRARIES crypt32 winhttp) # DPAPI for session data, HTTP for catalogues
endif()
list(APPEND PLATFORM_LIBRARIES ${CMAKE_DL_LIBS}) # plugin libraries (dlopen)

if(BUNGALOW_ENABLE_CEF)
    if(NOT BUNGALOW_UI_BACKEND STREQUAL "wtl")
        message(FATAL_ERROR "BUNGALOW_ENABLE_CEF currently requires BUNGALOW_UI_BACKEND=wtl")
    endif()
    find_package(cef CONFIG REQUIRED)

    # CEF headers need C++20, so the CEF host is its own library and the
    # client only sees the CEF-free SPEmbeddedBrowser / CefRuntime headers.
    file(GLOB CEF_HOST_SOURCES CONFIGURE_DEPENDS "windows/src/web/cef/*.cpp" "windows/src/web/cef/*.h")
    file(GLOB CEF_HOST_HEADERS CONFIGURE_DEPENDS "windows/include/web/*.h")
    add_library(bungalow-cef STATIC ${CEF_HOST_SOURCES} ${CEF_HOST_HEADERS} space/include/SPEmbeddedBrowser.h)
    set_target_properties(bungalow-cef PROPERTIES CXX_STANDARD 20)
    target_include_directories(bungalow-cef PRIVATE
        space/include
        windows/include
        wxwidgets/app/include)
    target_compile_definitions(bungalow-cef PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 UNICODE _UNICODE)
    target_link_libraries(bungalow-cef PUBLIC cef::cef PRIVATE nlohmann_json::nlohmann_json SQLite3::SQLite3)
    if(BUNGALOW_SHARED_LIBS)
        target_compile_definitions(bungalow-cef PRIVATE SPACE_SHARED) # Space's data comes from its DLL
    endif()
endif()

if(BUNGALOW_UI_BACKEND STREQUAL "wxwidgets" AND wxWidgets_USE_FILE)
    include(${wxWidgets_USE_FILE})
endif()

# Space: the UI toolkit, with swimming's Space element when swimming is on.
add_library(space ${BUNGALOW_LIBRARY_TYPE} ${SPACE_SOURCES} ${SPACE_HEADERS})
target_include_directories(space PUBLIC
    space/include
    ${LUA_INCLUDE_DIR}
    ${PNG_INCLUDE_DIRS}
    ${EXPAT_INCLUDE_DIRS})
target_link_libraries(space
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE PNG::PNG EXPAT::EXPAT elua ${LUA_LIBRARIES})
if(WIN32)
    target_compile_definitions(space PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
    target_link_libraries(space PRIVATE ${WIN32_PLATFORM_LIBRARIES})
endif()
if(BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    # SPNowPlayingBarElement embeds the wxwidgets player canvas, which the
    # client defines (so Space is a static library here).
    target_include_directories(space PRIVATE wxwidgets/include wxwidgets/app/include ${wxWidgets_INCLUDE_DIRS})
    target_compile_definitions(space PRIVATE BUNGALOW_ENABLE_PLAYER_CANVAS)
endif()
if(BUNGALOW_ENABLE_SWIMMING)
    # swimming-space's sources build with Space's headers and flags, into Space.
    target_link_libraries(space PRIVATE swimming-space PUBLIC swimming-bridge)
    target_include_directories(space PUBLIC swimming/space/include)
endif()
if(BUNGALOW_SHARED_LIBS)
    set_target_properties(space PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
    target_compile_definitions(space PUBLIC SPACE_SHARED PRIVATE SPACE_BUILDING)
    install(TARGETS space RUNTIME DESTINATION . LIBRARY DESTINATION .)
endif()

# The Windows platform layer: GDI+ graphics context, drag and drop, and with
# wtl the WinHTTP client, Media Foundation audio, UI dispatcher, WSL Mopidy
# host and music visualizer.
if(NOT BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    add_library(bungalow-win32 ${BUNGALOW_LIBRARY_TYPE} ${WIN32_PLATFORM_SOURCES})
    target_include_directories(bungalow-win32 PUBLIC windows/include)
    target_compile_definitions(bungalow-win32 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
    target_link_libraries(bungalow-win32 PUBLIC space PRIVATE ${WIN32_PLATFORM_LIBRARIES})
    if(BUNGALOW_SHARED_LIBS)
        set_target_properties(bungalow-win32 PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
        install(TARGETS bungalow-win32 RUNTIME DESTINATION .)
    endif()
endif()

if(BUNGALOW_SHARED_LIBS AND BUNGALOW_ENABLE_SWIMMING)
    install(TARGETS swimming-core swimming-js swimming-bridge RUNTIME DESTINATION .)
endif()

add_executable(bungalow-client
    ${BUNGALOW_SOURCES}
    ${BACKEND_SOURCES}
    ${BUNGALOW_HEADERS}
    ${BACKEND_HEADERS})

target_include_directories(bungalow-client PRIVATE
    ${PNG_INCLUDE_DIRS}
    ${EXPAT_INCLUDE_DIRS}
    bungalow/include)

if(BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
    target_include_directories(bungalow-client PRIVATE
        wxwidgets/include
        wxwidgets/app/include
        ${wxWidgets_INCLUDE_DIRS})
    target_compile_definitions(bungalow-client PRIVATE BUNGALOW_ENABLE_PLAYER_CANVAS)
else()
    target_include_directories(bungalow-client PRIVATE windows/include)
    if(BUNGALOW_UI_BACKEND STREQUAL "wtl")
        target_include_directories(bungalow-client PRIVATE "${WTL_INCLUDE_DIR}" wxwidgets/app/include)
        target_compile_definitions(bungalow-client PRIVATE BUNGALOW_WTL)
    endif()
    target_compile_definitions(bungalow-client PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
endif()

# The target keeps its name; the executable is bungalow(.exe).
set_target_properties(bungalow-client PROPERTIES OUTPUT_NAME bungalow)

target_link_libraries(bungalow-client PRIVATE
    space
    ${PLATFORM_LIBRARIES}
    nlohmann_json::nlohmann_json
    PNG::PNG
    EXPAT::EXPAT)
if(TARGET bungalow-win32)
    target_link_libraries(bungalow-client PRIVATE bungalow-win32)
endif()

if(WIN32)
    set_target_properties(bungalow-client PROPERTIES WIN32_EXECUTABLE TRUE)
    # The application icon (assets/ic_launcher.ico).
    enable_language(RC)
    target_sources(bungalow-client PRIVATE windows/bungalow-client.rc)
    set_source_files_properties(windows/bungalow-client.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/ic_launcher.ico")
    target_include_directories(bungalow-client PRIVATE windows/include)
endif()

if(BUNGALOW_ENABLE_CEF)
    target_compile_definitions(bungalow-client PRIVATE BUNGALOW_CEF)
    target_link_libraries(bungalow-client PRIVATE bungalow-cef)
    # Chromium needs the Windows 10 compatibility manifest and, since this exe
    # also runs CEF's renderer processes, an 8 MiB main-thread stack.
    target_sources(bungalow-client PRIVATE windows/bungalow-client.manifest)
    target_link_options(bungalow-client PRIVATE /STACK:0x800000)
    cef_copy_runtime(bungalow-client)
    cef_install_runtime(.)
endif()

if(BUNGALOW_ENABLE_SWIMMING)
    target_compile_definitions(bungalow-client PRIVATE BUNGALOW_SWIMMING)
endif()

# Python plugins: the interpreter is linked in, its standard library is copied
# next to the executable as python/Lib (where PythonHost looks for it).
if(BUNGALOW_ENABLE_PYTHON)
    set(BUNGALOW_PYTHON_STDLIB "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/python3/Lib")
    if(NOT EXISTS "${BUNGALOW_PYTHON_STDLIB}")
        # Outside Windows vcpkg keeps it in lib/python3.x.
        file(GLOB BUNGALOW_PYTHON_STDLIB "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib/python3.*")
    endif()
    if(NOT BUNGALOW_PYTHON_STDLIB OR NOT EXISTS "${BUNGALOW_PYTHON_STDLIB}")
        message(FATAL_ERROR "The Python standard library was not found under ${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
    endif()
    # On Windows vcpkg builds Python as a DLL even for a static triplet: the
    # interpreter DLL goes next to the executable, the compiled standard
    # modules (.pyd) to python/DLLs.
    set(BUNGALOW_PYTHON_RUNTIME_COMMANDS)
    if(WIN32)
        set(BUNGALOW_PYTHON_PREFIX "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            file(GLOB BUNGALOW_PYTHON_DLLS "${BUNGALOW_PYTHON_PREFIX}/debug/bin/python3*.dll")
            file(GLOB BUNGALOW_PYTHON_PYDS "${BUNGALOW_PYTHON_PREFIX}/debug/bin/*.pyd")
        else()
            file(GLOB BUNGALOW_PYTHON_DLLS "${BUNGALOW_PYTHON_PREFIX}/bin/python3*.dll")
            file(GLOB BUNGALOW_PYTHON_PYDS "${BUNGALOW_PYTHON_PREFIX}/bin/*.pyd")
        endif()
        if(BUNGALOW_PYTHON_DLLS)
            list(APPEND BUNGALOW_PYTHON_RUNTIME_COMMANDS
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BUNGALOW_PYTHON_DLLS} "${CMAKE_BINARY_DIR}")
            install(FILES ${BUNGALOW_PYTHON_DLLS} DESTINATION .)
        endif()
        if(BUNGALOW_PYTHON_PYDS)
            list(APPEND BUNGALOW_PYTHON_RUNTIME_COMMANDS
                COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/python/DLLs"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${BUNGALOW_PYTHON_PYDS} "${CMAKE_BINARY_DIR}/python/DLLs")
            install(FILES ${BUNGALOW_PYTHON_PYDS} DESTINATION python/DLLs)
        endif()
    endif()
    add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/python/stdlib.stamp"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${BUNGALOW_PYTHON_STDLIB}" "${CMAKE_BINARY_DIR}/python/Lib"
        ${BUNGALOW_PYTHON_RUNTIME_COMMANDS}
        COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_BINARY_DIR}/python/stdlib.stamp"
        COMMENT "Copying the Python standard library")
    add_custom_target(bungalow-python-stdlib ALL DEPENDS "${CMAKE_BINARY_DIR}/python/stdlib.stamp")

    # Everything that embeds Python links this. With MSVC a Debug build links
    # the debug Python DLL, so its headers must be the debug ones too
    # (pybind11 otherwise picks the release headers, whose structs differ).
    add_library(bungalow-python INTERFACE)
    target_compile_definitions(bungalow-python INTERFACE BUNGALOW_PYTHON)
    if(MSVC)
        target_compile_definitions(bungalow-python INTERFACE $<$<CONFIG:Debug>:Py_DEBUG>)
    endif()
    target_link_libraries(bungalow-python INTERFACE pybind11::embed)

    target_link_libraries(bungalow-client PRIVATE bungalow-python)
    add_dependencies(bungalow-client bungalow-python-stdlib)
    install(DIRECTORY "${BUNGALOW_PYTHON_STDLIB}/" DESTINATION python/Lib
        PATTERN "__pycache__" EXCLUDE PATTERN "test" EXCLUDE)
endif()

if(BUNGALOW_ENABLE_GIT)
    target_link_libraries(bungalow-client PRIVATE bungalow-git)
endif()

install(TARGETS bungalow-client RUNTIME DESTINATION .)

# The swimming viewer: one swimming app in a Space window of the UI backend,
# or one frame rendered to a PNG with --out, on the same Space library as the
# client.
if(BUNGALOW_ENABLE_SWIMMING AND BUNGALOW_BUILD_SWIMMING_VIEWER)
    if(BUNGALOW_UI_BACKEND STREQUAL "wxwidgets")
        add_executable(swimming-viewer
            wxwidgets/swimming/main.cpp
            wxwidgets/src/SwimmingScheduler.cpp
            wxwidgets/src/WxWidgetsGraphicsContext.cpp)
        target_include_directories(swimming-viewer PRIVATE wxwidgets/include ${wxWidgets_INCLUDE_DIRS})
        target_link_libraries(swimming-viewer PRIVATE ${wxWidgets_LIBRARIES})
        # The Space library of this backend embeds the client's player canvas,
        # so the viewer builds its own copy of Space without it.
        target_sources(swimming-viewer PRIVATE ${SPACE_SOURCES} ${SPACE_HEADERS})
        target_include_directories(swimming-viewer PRIVATE
            ${LUA_INCLUDE_DIR} ${PNG_INCLUDE_DIRS} ${EXPAT_INCLUDE_DIRS} space/include)
        target_link_libraries(swimming-viewer PRIVATE
            swimming-space nlohmann_json::nlohmann_json PNG::PNG EXPAT::EXPAT ${LUA_LIBRARIES} elua)
    else()
        add_executable(swimming-viewer windows/swimming/main.cpp)
        target_compile_definitions(swimming-viewer PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0601)
        target_link_libraries(swimming-viewer PRIVATE bungalow-win32 space user32 gdi32 gdiplus ole32 comctl32)
    endif()
    set_target_properties(swimming-viewer PROPERTIES OUTPUT_NAME swimming)
    install(TARGETS swimming-viewer RUNTIME DESTINATION .)
endif()

if(BUILD_TESTING)
    add_executable(bungalow-template-test
        space/tests/SPTemplateTest.cpp
        space/src/SPTemplate.cpp)
    target_include_directories(bungalow-template-test PRIVATE
        ${LUA_INCLUDE_DIR}
        space/include
        elua/include)
    target_link_libraries(bungalow-template-test PRIVATE nlohmann_json::nlohmann_json elua)
    add_test(NAME bungalow-template-test COMMAND bungalow-template-test)

    add_executable(bungalow-native-app-test
        space/tests/SPNativeAppTest.cpp
        space/src/SPNativeApp.cpp
        space/src/SPTemplate.cpp)
    target_include_directories(bungalow-native-app-test PRIVATE
        ${LUA_INCLUDE_DIR}
        space/include
        elua/include)
    target_link_libraries(bungalow-native-app-test PRIVATE nlohmann_json::nlohmann_json elua)
    add_test(NAME bungalow-native-app-test COMMAND bungalow-native-app-test)

    add_executable(bungalow-uri-store-test
        space/tests/SPUriStoreTest.cpp
        space/src/SPUriStore.cpp)
    target_include_directories(bungalow-uri-store-test PRIVATE space/include)
    target_link_libraries(bungalow-uri-store-test PRIVATE nlohmann_json::nlohmann_json)
    add_test(NAME bungalow-uri-store-test COMMAND bungalow-uri-store-test)

    add_executable(bungalow-table-element-test space/tests/SPTableElementTest.cpp)
    target_link_libraries(bungalow-table-element-test PRIVATE space)
    add_test(NAME bungalow-table-element-test COMMAND bungalow-table-element-test)

    add_executable(bungalow-rich-text-test
        space/tests/SPRichTextTest.cpp
        space/src/SPRichText.cpp)
    target_include_directories(bungalow-rich-text-test PRIVATE space/include)
    add_test(NAME bungalow-rich-text-test COMMAND bungalow-rich-text-test)

    add_executable(bungalow-string-test space/tests/SPStringTest.cpp)
    target_include_directories(bungalow-string-test PRIVATE space/include)
    add_test(NAME bungalow-string-test COMMAND bungalow-string-test)

    # What may come in (no peer-to-peer file-sharing links) and go out (no files).
    add_executable(bungalow-content-policy-test
        space/tests/SPContentPolicyTest.cpp
        space/src/SPContentPolicy.cpp)
    target_include_directories(bungalow-content-policy-test PRIVATE space/include)
    add_test(NAME bungalow-content-policy-test COMMAND bungalow-content-policy-test)

    add_executable(bungalow-xml-parser-test
        space/tests/SPXmlParserTest.cpp
        space/src/SPXmlParser.cpp)
    target_include_directories(bungalow-xml-parser-test PRIVATE space/include)
    target_link_libraries(bungalow-xml-parser-test PRIVATE EXPAT::EXPAT)
    add_test(NAME bungalow-xml-parser-test COMMAND bungalow-xml-parser-test)

    add_executable(bungalow-site-uri-test
        bungalow/tests/SiteUriTest.cpp
        bungalow/src/web/SiteUri.cpp)
    target_include_directories(bungalow-site-uri-test PRIVATE bungalow/include)
    add_test(NAME bungalow-site-uri-test COMMAND bungalow-site-uri-test)

    add_executable(bungalow-aspect-test
        bungalow/tests/AspectTest.cpp
        bungalow/src/search/SearchManager.cpp)
    target_include_directories(bungalow-aspect-test PRIVATE bungalow/include)
    add_test(NAME bungalow-aspect-test COMMAND bungalow-aspect-test)

    add_executable(bungalow-search-grouping-test
        bungalow/tests/SearchGroupingTest.cpp
        bungalow/src/search/SearchGrouping.cpp
        space/src/SPContentPolicy.cpp)
    target_include_directories(bungalow-search-grouping-test PRIVATE bungalow/include space/include)
    add_test(NAME bungalow-search-grouping-test COMMAND bungalow-search-grouping-test)

    add_executable(bungalow-release-assembly-test
        bungalow/tests/ReleaseAssemblyTest.cpp
        bungalow/src/app/catalogue/ArtistAssembly.cpp
        bungalow/src/app/catalogue/EntityStore.cpp
        bungalow/src/app/catalogue/ReleaseAssembly.cpp
        bungalow/src/search/SearchGrouping.cpp)
    target_include_directories(bungalow-release-assembly-test PRIVATE bungalow/include space/include)
    if(TARGET nlohmann_json::nlohmann_json)
        target_link_libraries(bungalow-release-assembly-test PRIVATE nlohmann_json::nlohmann_json)
    endif()
    add_test(NAME bungalow-release-assembly-test COMMAND bungalow-release-assembly-test)

    if(TARGET SQLite3::SQLite3)
        add_executable(bungalow-rootlist-test
            bungalow/tests/RootlistTest.cpp
            bungalow/src/Database.cpp
            bungalow/src/models/SPSession.cpp
            bungalow/src/playlist/LocalPlaylistService.cpp
            bungalow/src/playlist/Playlist.cpp
            bungalow/src/playlist/PlaylistPolicy.cpp
            space/src/SPContentPolicy.cpp
            bungalow/src/playlist/RootlistEvents.cpp
            bungalow/src/playlist/RootlistManager.cpp
            bungalow/src/playlist/Upsl.cpp
            bungalow/src/service/PlaylistService.cpp
            bungalow/src/service/SessionCipher.cpp)
        target_include_directories(bungalow-rootlist-test PRIVATE bungalow/include space/include)
        target_link_libraries(bungalow-rootlist-test PRIVATE SQLite3::SQLite3 nlohmann_json::nlohmann_json)
        if(WIN32)
            target_link_libraries(bungalow-rootlist-test PRIVATE crypt32)
        endif()
        add_test(NAME bungalow-rootlist-test COMMAND bungalow-rootlist-test)

        # The playlist model (changes, diffs, merges), XSPF and git playlist URIs.
        add_executable(bungalow-playlist-test
            bungalow/tests/PlaylistTest.cpp
            bungalow/src/playlist/MusikRef.cpp
            bungalow/src/playlist/Playlist.cpp
            bungalow/src/playlist/PlaylistPolicy.cpp
            space/src/SPContentPolicy.cpp
            bungalow/src/playlist/Upsl.cpp
            bungalow/src/playlist/Xspf.cpp
            bungalow/src/playlist/git/GitPlaylistUri.cpp)
        target_include_directories(bungalow-playlist-test PRIVATE bungalow/include space/include)
        target_link_libraries(bungalow-playlist-test PRIVATE nlohmann_json::nlohmann_json EXPAT::EXPAT)
        add_test(NAME bungalow-playlist-test COMMAND bungalow-playlist-test)

        if(BUNGALOW_ENABLE_GIT)
            # GitPlaylistService against repositories in a temporary folder.
            add_executable(bungalow-git-playlist-test
                bungalow/tests/GitPlaylistTest.cpp
                bungalow/src/models/SPSession.cpp
                bungalow/src/playlist/Playlist.cpp
                bungalow/src/playlist/PlaylistPolicy.cpp
                space/src/SPContentPolicy.cpp
                bungalow/src/playlist/Upsl.cpp
                bungalow/src/playlist/Xspf.cpp
                bungalow/src/playlist/git/GitHubPlaylistService.cpp
                bungalow/src/playlist/git/GitPlaylistService.cpp
                bungalow/src/playlist/git/GitPlaylistUri.cpp
                bungalow/src/service/HttpClient.cpp
                bungalow/src/service/PlaylistService.cpp
                bungalow/src/service/SessionCipher.cpp)
            target_include_directories(bungalow-git-playlist-test PRIVATE bungalow/include space/include)
            target_link_libraries(bungalow-git-playlist-test PRIVATE
                bungalow-git nlohmann_json::nlohmann_json EXPAT::EXPAT)
            if(WIN32)
                target_link_libraries(bungalow-git-playlist-test PRIVATE crypt32 winhttp)
            endif()
            add_test(NAME bungalow-git-playlist-test COMMAND bungalow-git-playlist-test)

            # RadiclePlaylistService against a stand-in Radicle network (real git).
            add_executable(bungalow-radicle-playlist-test
                bungalow/tests/RadiclePlaylistTest.cpp
                bungalow/src/models/SPSession.cpp
                bungalow/src/playlist/Playlist.cpp
                bungalow/src/playlist/PlaylistPolicy.cpp
                space/src/SPContentPolicy.cpp
                bungalow/src/playlist/Upsl.cpp
                bungalow/src/playlist/Xspf.cpp
                bungalow/src/playlist/git/GitPlaylistService.cpp
                bungalow/src/playlist/git/GitPlaylistUri.cpp
                bungalow/src/playlist/git/RadiclePlaylistService.cpp
                bungalow/src/service/PlaylistService.cpp
                bungalow/src/service/Process.cpp
                bungalow/src/service/SessionCipher.cpp)
            target_include_directories(bungalow-radicle-playlist-test PRIVATE bungalow/include space/include)
            target_link_libraries(bungalow-radicle-playlist-test PRIVATE
                bungalow-git nlohmann_json::nlohmann_json EXPAT::EXPAT)
            if(WIN32)
                target_link_libraries(bungalow-radicle-playlist-test PRIVATE crypt32)
            endif()
            add_test(NAME bungalow-radicle-playlist-test COMMAND bungalow-radicle-playlist-test)
        endif()

        file(GLOB BUNGALOW_MODEL_SOURCES CONFIGURE_DEPENDS "bungalow/src/models/*.cpp")
        add_executable(bungalow-music-entity-test
            bungalow/tests/MusicEntityTest.cpp
            bungalow/src/Database.cpp
            bungalow/src/app/library/MusicEntity.cpp
            bungalow/src/app/library/MusicEntityRepository.cpp
            bungalow/src/app/playlist/PlaylistItemRow.cpp
            bungalow/src/service/SessionCipher.cpp
            ${BUNGALOW_MODEL_SOURCES})
        target_include_directories(bungalow-music-entity-test PRIVATE bungalow/include)
        target_link_libraries(bungalow-music-entity-test PRIVATE SQLite3::SQLite3 nlohmann_json::nlohmann_json)
        if(WIN32)
            target_link_libraries(bungalow-music-entity-test PRIVATE crypt32)
        endif()
        add_test(NAME bungalow-music-entity-test COMMAND bungalow-music-entity-test)

        add_executable(bungalow-catalogue-test
            bungalow/tests/CatalogueTest.cpp
            bungalow/src/Database.cpp
            bungalow/src/app/catalogue/CatalogueEntities.cpp
            bungalow/src/app/catalogue/CatalogueLibrary.cpp
            bungalow/src/app/catalogue/CatalogueSearchProvider.cpp
            bungalow/src/app/catalogue/CatalogueUri.cpp
            bungalow/src/app/catalogue/EntityStore.cpp
            bungalow/src/search/SearchGrouping.cpp
            space/src/SPContentPolicy.cpp
            bungalow/src/app/library/MusicEntity.cpp
            bungalow/src/app/library/MusicEntityRepository.cpp
            bungalow/src/app/musicbrainz/MusicBrainzService.cpp
            bungalow/src/search/SearchManager.cpp
            bungalow/src/service/HttpClient.cpp
            bungalow/src/service/SessionCipher.cpp
            ${BUNGALOW_MODEL_SOURCES})
        target_include_directories(bungalow-catalogue-test PRIVATE bungalow/include space/include)
        target_link_libraries(bungalow-catalogue-test PRIVATE SQLite3::SQLite3 nlohmann_json::nlohmann_json)
        if(WIN32)
            target_link_libraries(bungalow-catalogue-test PRIVATE crypt32 winhttp)
        endif()
        add_test(NAME bungalow-catalogue-test COMMAND bungalow-catalogue-test)

        add_executable(bungalow-production-test
            bungalow/tests/ProductionTest.cpp
            bungalow/src/Database.cpp
            bungalow/src/models/SPFileRow.cpp
            bungalow/src/models/SPProduction.cpp)
        target_include_directories(bungalow-production-test PRIVATE bungalow/include)
        target_link_libraries(bungalow-production-test PRIVATE SQLite3::SQLite3)
        add_test(NAME bungalow-production-test COMMAND bungalow-production-test)

        add_executable(bungalow-youtube-test
            bungalow/tests/YouTubeTest.cpp
            bungalow/src/app/catalogue/CatalogueUri.cpp
            bungalow/src/app/youtube/YouTubeMusicService.cpp
            bungalow/src/app/youtube/YouTubeSearch.cpp
            bungalow/src/app/youtube/YouTubeSearchProvider.cpp
            bungalow/src/models/SPSession.cpp
            bungalow/src/service/HttpClient.cpp
            bungalow/src/service/MediaService.cpp
            bungalow/src/service/MusicService.cpp
            bungalow/src/service/SessionCipher.cpp)
        target_include_directories(bungalow-youtube-test PRIVATE bungalow/include space/include)
        target_link_libraries(bungalow-youtube-test PRIVATE nlohmann_json::nlohmann_json)
        if(WIN32)
            target_link_libraries(bungalow-youtube-test PRIVATE crypt32 winhttp)
        endif()
        add_test(NAME bungalow-youtube-test COMMAND bungalow-youtube-test)

        add_executable(bungalow-mopidy-test
            bungalow/tests/MopidyTest.cpp
            bungalow/src/app/mopidy/MopidyMusicService.cpp
            bungalow/src/app/mopidy/MopidyRpc.cpp
            bungalow/src/app/mopidy/MopidySearchProvider.cpp
            bungalow/src/models/SPSession.cpp
            bungalow/src/service/HttpClient.cpp
            bungalow/src/service/MediaService.cpp
            bungalow/src/service/MusicService.cpp
            bungalow/src/service/ServiceManager.cpp
            bungalow/src/service/AccountManager.cpp
            bungalow/src/service/SessionCipher.cpp)
        target_include_directories(bungalow-mopidy-test PRIVATE bungalow/include space/include)
        target_link_libraries(bungalow-mopidy-test PRIVATE nlohmann_json::nlohmann_json)
        if(WIN32)
            target_link_libraries(bungalow-mopidy-test PRIVATE crypt32 winhttp)
        endif()
        add_test(NAME bungalow-mopidy-test COMMAND bungalow-mopidy-test)

        add_executable(bungalow-service-test
            bungalow/tests/ServiceTest.cpp
            bungalow/src/Database.cpp
            bungalow/src/models/SPSession.cpp
            bungalow/src/service/AccountManager.cpp
            bungalow/src/service/AvailabilityResolver.cpp
            bungalow/src/service/BackgroundWorker.cpp
            bungalow/src/service/MediaService.cpp
            bungalow/src/service/MusicService.cpp
            bungalow/src/service/PlaybackCoordinator.cpp
            bungalow/src/service/ResolutionStore.cpp
            bungalow/src/service/ServiceManager.cpp
            bungalow/src/service/SessionCipher.cpp)
        target_include_directories(bungalow-service-test PRIVATE bungalow/include)
        target_link_libraries(bungalow-service-test PRIVATE SQLite3::SQLite3 nlohmann_json::nlohmann_json)
        if(WIN32)
            target_link_libraries(bungalow-service-test PRIVATE crypt32)
        endif()
        add_test(NAME bungalow-service-test COMMAND bungalow-service-test)

        # The sample plugin: a reference for plugin authors, built exactly as
        # an external one (it sees only bungalow/include/plugin), and loaded
        # from its own folder by the plugin test.
        add_library(bungalow-sample-plugin MODULE bungalow/examples/plugin/SamplePlugin.cpp)
        target_include_directories(bungalow-sample-plugin PRIVATE bungalow/include)
        set_target_properties(bungalow-sample-plugin PROPERTIES
            PREFIX ""
            CXX_VISIBILITY_PRESET hidden
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-plugins"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-plugins")

        # The sample catalogue plugin, in a folder of its own.
        add_library(bungalow-sample-catalogue-plugin MODULE bungalow/examples/plugin/catalogue/SampleCatalogue.cpp)
        target_include_directories(bungalow-sample-catalogue-plugin PRIVATE bungalow/include)
        set_target_properties(bungalow-sample-catalogue-plugin PROPERTIES
            PREFIX ""
            CXX_VISIBILITY_PRESET hidden
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-catalogue-plugins"
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-catalogue-plugins")

        add_executable(bungalow-plugin-test
            bungalow/tests/PluginTest.cpp
            bungalow/src/models/SPSession.cpp
            bungalow/src/plugin/AppSettings.cpp
            bungalow/src/plugin/ComServiceAdapter.cpp
            bungalow/src/plugin/PluginManager.cpp
            bungalow/src/playlist/Playlist.cpp
            bungalow/src/playlist/PlaylistPolicy.cpp
            space/src/SPContentPolicy.cpp
            bungalow/src/service/PlaylistService.cpp
            bungalow/src/service/AccountManager.cpp
            bungalow/src/service/MediaService.cpp
            bungalow/src/service/MusicService.cpp
            bungalow/src/service/ServiceManager.cpp
            bungalow/src/service/SessionCipher.cpp)
        target_include_directories(bungalow-plugin-test PRIVATE bungalow/include space/include)
        target_compile_definitions(bungalow-plugin-test PRIVATE
            BUNGALOW_TEST_PLUGIN_DIR="$<TARGET_FILE_DIR:bungalow-sample-plugin>"
            BUNGALOW_TEST_CATALOGUE_PLUGIN_DIR="$<TARGET_FILE_DIR:bungalow-sample-catalogue-plugin>")
        target_link_libraries(bungalow-plugin-test PRIVATE nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})
        if(WIN32)
            target_link_libraries(bungalow-plugin-test PRIVATE crypt32)
        endif()
        add_dependencies(bungalow-plugin-test bungalow-sample-plugin bungalow-sample-catalogue-plugin)
        add_test(NAME bungalow-plugin-test COMMAND bungalow-plugin-test)

        if(BUNGALOW_ENABLE_PYTHON)
            # Loads bungalow/examples/plugin/sample_plugin.py through the embedded interpreter.
            add_executable(bungalow-python-plugin-test
                bungalow/tests/PythonPluginTest.cpp
                bungalow/src/models/SPSession.cpp
                bungalow/src/plugin/AppSettings.cpp
                bungalow/src/plugin/ComServiceAdapter.cpp
                bungalow/src/plugin/PluginManager.cpp
                bungalow/src/plugin/PythonHost.cpp
                bungalow/src/playlist/Playlist.cpp
                bungalow/src/playlist/PlaylistPolicy.cpp
                space/src/SPContentPolicy.cpp
                bungalow/src/service/PlaylistService.cpp
                bungalow/src/service/AccountManager.cpp
                bungalow/src/service/MediaService.cpp
                bungalow/src/service/MusicService.cpp
                bungalow/src/service/ServiceManager.cpp
                bungalow/src/service/SessionCipher.cpp)
            target_include_directories(bungalow-python-plugin-test PRIVATE bungalow/include space/include)
            target_compile_definitions(bungalow-python-plugin-test PRIVATE
                BUNGALOW_TEST_PYTHON_HOME="${CMAKE_BINARY_DIR}/python"
                BUNGALOW_TEST_PYTHON_PLUGIN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/bungalow/examples/plugin")
            target_link_libraries(bungalow-python-plugin-test PRIVATE
                nlohmann_json::nlohmann_json bungalow-python ${CMAKE_DL_LIBS})
            if(WIN32)
                target_link_libraries(bungalow-python-plugin-test PRIVATE crypt32)
            endif()
            add_dependencies(bungalow-python-plugin-test bungalow-python-stdlib)
            add_test(NAME bungalow-python-plugin-test COMMAND bungalow-python-plugin-test)
        endif()
    endif()

    if(BUNGALOW_ENABLE_SWIMMING)
        add_executable(bungalow-swimming-app-test
            space/tests/SPSwimmingAppTest.cpp
            space/src/SPSwimmingApp.cpp)
        target_include_directories(bungalow-swimming-app-test PRIVATE space/include)
        target_compile_definitions(bungalow-swimming-app-test PRIVATE BUNGALOW_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(bungalow-swimming-app-test PRIVATE swimming-bridge nlohmann_json::nlohmann_json)
        add_test(NAME bungalow-swimming-app-test COMMAND bungalow-swimming-app-test)
    endif()
endif()
