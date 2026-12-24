cmake_minimum_required(VERSION 3.21)

# Builds ChiaKeyCore and the engine chain it wraps for non-Xcode hosts.
# The macOS IMK host does not use this file; it builds from Takao.xcodeproj.
project(ChiaKeyCore LANGUAGES C CXX)

include(CTest)

get_filename_component(CHIAKEY_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
get_filename_component(CHIAKEY_ROOT "${CHIAKEY_SOURCE}/.." ABSOLUTE)

# Same order as Scripts/test-core-smoke.sh, so both pick the same database.
# That script fills the cache entry by downloading a release.
set(CHIAKEY_LEXICON_SEARCH
    "$ENV{HOME}/Library/Application Support/ChiaKey/Lexicons/active/ChiaKeySource.db"
    "${CHIAKEY_SOURCE}/Distributions/Takao/CookedDatabase/ChiaKeySource.db"
    "$ENV{HOME}/Library/Application Support/ChiaKey/Lexicons-smoke-cache/active/ChiaKeySource.db")
set(CHIAKEY_LEXICON_DEFAULT "")
foreach(candidate IN LISTS CHIAKEY_LEXICON_SEARCH)
    if(EXISTS "${candidate}")
        set(CHIAKEY_LEXICON_DEFAULT "${candidate}")
        break()
    endif()
endforeach()
set(CHIAKEY_LEXICON_DATABASE "${CHIAKEY_LEXICON_DEFAULT}"
    CACHE FILEPATH "ChiaKeySource.db used by the smoke test")

# --- third-party -------------------------------------------------------------

add_library(chiakey_third_party STATIC
    "${CHIAKEY_SOURCE}/ExternalLibraries/sqlite/sqlite3.c"
    "${CHIAKEY_SOURCE}/ExternalLibraries/expat/lib/xmlparse.c"
    "${CHIAKEY_SOURCE}/ExternalLibraries/expat/lib/xmlrole.c"
    "${CHIAKEY_SOURCE}/ExternalLibraries/expat/lib/xmltok.c"
)
target_include_directories(chiakey_third_party PUBLIC
    "${CHIAKEY_SOURCE}/ExternalLibraries/sqlite"
    "${CHIAKEY_SOURCE}/ExternalLibraries/expat/lib"
)
target_compile_definitions(chiakey_third_party
    PRIVATE
        SQLITE_THREADSAFE=1
        SQLITE_OMIT_LOAD_EXTENSION
        _CRT_SECURE_NO_WARNINGS
    PUBLIC
        XML_STATIC
)
if(WIN32)
    # Selects expat's winconfig.h, which carries the settings below.
    target_compile_definitions(chiakey_third_party PRIVATE COMPILED_FROM_DSP)
else()
    # Everywhere else expat expects the autotools-generated expat_config.h,
    # which this tree does not ship, so pass its contents directly.
    if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
        set(CHIAKEY_EXPAT_BYTEORDER 4321)
    else()
        set(CHIAKEY_EXPAT_BYTEORDER 1234)
    endif()
    target_compile_definitions(chiakey_third_party PRIVATE
        HAVE_MEMMOVE
        XML_NS=1
        XML_DTD=1
        XML_CONTEXT_BYTES=1024
        BYTEORDER=${CHIAKEY_EXPAT_BYTEORDER}
    )
endif()
set_target_properties(chiakey_third_party PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- core --------------------------------------------------------------------

add_library(chiakey_core STATIC
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/ChiaKeyCore.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/ChiaKeyCoreC.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/LexiconPackageManifest.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/LexiconPackageSignature.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/LexiconPackageStore.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/LexiconProbes.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/UserPhraseStore.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/OpenVanilla/Source/OVFrameworkInfo.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/PlainVanilla/Source/PVPropertyListExpat.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/Formosa/Source/Mandarin.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/Senshu/Source/Node.cpp"
    "${CHIAKEY_SOURCE}/ModulePackages/OVIMMandarin/OVIMSmartMandarin.cpp"
    "${CHIAKEY_SOURCE}/ModulePackages/OVIMMandarin/OVIMTraditionalMandarin.cpp"
    "${CHIAKEY_SOURCE}/ModulePackages/OVIMMandarin/OVAFAssociatedPhrase.cpp"
    "${CHIAKEY_SOURCE}/ModulePackages/OVIMGeneric/OVIMGeneric.cpp"
    "${CHIAKEY_SOURCE}/ModulePackages/OVIMGeneric/OVIMGenericPackage.cpp"
)
target_compile_features(chiakey_core PUBLIC cxx_std_17)
target_include_directories(chiakey_core PUBLIC
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Headers"
    "${CHIAKEY_SOURCE}/Frameworks/OpenVanilla/Headers"
    "${CHIAKEY_SOURCE}/Frameworks/PlainVanilla/Headers"
    "${CHIAKEY_SOURCE}/Frameworks/Formosa/Headers"
    "${CHIAKEY_SOURCE}/Frameworks/Senshu/Headers"
    "${CHIAKEY_SOURCE}/ModulePackages/OVIMMandarin"
    "${CHIAKEY_SOURCE}/ModulePackages/OVIMGeneric"
)
# Must match Takao.xcodeproj: these name the lexicon's table prefixes, so a
# mismatch compiles cleanly and then finds no data at runtime.
target_compile_definitions(chiakey_core PUBLIC
    OV_USE_SQLITE
    OVIMMANDARIN_IDENTIFIER=\"Mandarin\"
    OVIMMANDARIN_PUNCTUATIONS_TABLE_PREFIX=\"Punctuations\"
    OVIMSMARTMANDARIN_IDENTIFIER=\"SmartMandarin\"
    OVIMTRADITIONALMANDARIN_IDENTIFIER=\"TraditionalMandarin\"
    OVIMTRADITIONALMANDARIN_USE_ABSOLUTE_ORDER_QUERY_STRING=1
    OVAFASSOCIATEDPHRASE_IDENTIFIER=\"AssociatedPhrase\"
    OVIMGENERIC_IDENTIFIER_PREFIX=\"Generic\"
)
target_link_libraries(chiakey_core PUBLIC chiakey_third_party)
set_target_properties(chiakey_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(WIN32)
    # The engine branches on WIN32, which MSVC does not predefine (it defines
    # only _WIN32). Without this the POSIX branches compile and fail on dirent.h.
    target_compile_definitions(chiakey_core PUBLIC
        WIN32
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
    )
    target_sources(chiakey_core PRIVATE
        "${CHIAKEY_SOURCE}/ModulePackages/OVAFReverseLookup/OVAFReverseLookup.cpp"
        "${CHIAKEY_SOURCE}/ModulePackages/OVAFReverseLookup/OVAFReverseLookupPackage.cpp")
    target_include_directories(chiakey_core PRIVATE "${CHIAKEY_SOURCE}/ModulePackages/OVAFReverseLookup")
    target_compile_definitions(chiakey_core PRIVATE
        OVAFREVERSELOOKUP_IDENTIFIER_PREFIX="ReverseLookup"
        "OVAFREVERSELOOKUP_SOURCE_TABLE_PATTERNS_SEMICOLON_SEPARATED=\"Generic-*\;Mandarin-bpmf-cin\"")
    # SHGetFolderPathW, used by OVDirectoryHelper for the user data directory.
    # bcrypt: ECDSA verification of the V2 lexicon manifest.
    target_link_libraries(chiakey_core PUBLIC shell32 bcrypt)
elseif(APPLE)
    # Under __APPLE__ the headers include each other framework-style, as
    # <OpenVanilla/...>; the shim directory is a tree of symlinks serving that.
    target_include_directories(chiakey_core PUBLIC
        "${CHIAKEY_SOURCE}/Frameworks/HeaderShims")
    # ECDSA verification of the V2 lexicon manifest.
    target_link_libraries(chiakey_core PUBLIC
        "-framework Security" "-framework CoreFoundation")
endif()

# Linux has no system ECDSA; ON on a Mac only to test this verifier. Windows keeps CNG.
option(CHIAKEY_OPENSSL_VERIFIER
       "Verify V2 lexicon signatures with OpenSSL (always on off Apple and Windows; ignored on Windows)" OFF)
if(NOT WIN32 AND (CHIAKEY_OPENSSL_VERIFIER OR NOT APPLE))
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_link_libraries(chiakey_core PUBLIC OpenSSL::Crypto)
    target_compile_definitions(chiakey_core PUBLIC CHIAKEY_OPENSSL_VERIFIER)
endif()

if(MSVC)
    # The sources carry UTF-8 literals; without /utf-8 MSVC reads them as ANSI.
    target_compile_options(chiakey_core PUBLIC /utf-8 /bigobj)
    # Left at the CMake default. A TSF DLL wants the static runtime, so whoever
    # links this must set CMAKE_MSVC_RUNTIME_LIBRARY for both or neither.
endif()

# --- lexicon download --------------------------------------------------------

# Separate from chiakey_core so the engine (and the TSF DLL) never links a
# network library.
add_library(chiakey_lexicon_download STATIC
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/LexiconDownload.cpp"
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source/LexiconHttpFetcher.cpp")
target_include_directories(chiakey_lexicon_download PRIVATE
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source")
target_link_libraries(chiakey_lexicon_download PUBLIC chiakey_core)
if(WIN32)
    target_link_libraries(chiakey_lexicon_download PUBLIC winhttp)
else()
    find_package(CURL REQUIRED)
    target_link_libraries(chiakey_lexicon_download PUBLIC CURL::libcurl)
endif()
if(APPLE)
    # the system proxy settings
    target_link_libraries(chiakey_lexicon_download PUBLIC "-framework CFNetwork")
endif()

# What installers run to download, check and install a package; probes need a
# process with no engine in use.
add_executable(chiakey_lexicon_package_tool
    "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tools/LexiconPackageTool.cpp")
target_link_libraries(chiakey_lexicon_package_tool PRIVATE
    chiakey_lexicon_download)
# what the tool reports in its User-Agent when no --app-version is passed
set(CHIAKEY_TOOL_VERSION "" CACHE STRING "App version of LexiconPackageTool")
if(CHIAKEY_TOOL_VERSION)
    target_compile_definitions(chiakey_lexicon_package_tool PRIVATE
        CHIAKEY_VERSION_STRING="${CHIAKEY_TOOL_VERSION}")
endif()

# --- smoke test --------------------------------------------------------------

if(BUILD_TESTING)
    add_executable(chiakey_core_smoke
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tests/ChiaKeyCoreSmoke.cpp")
    target_link_libraries(chiakey_core_smoke PRIVATE chiakey_core)
    # makes its own V2 package with the package internals' SHA-256
    target_include_directories(chiakey_core_smoke PRIVATE
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source")

    # Not a test: run by hand to measure what a keystroke costs.
    add_executable(chiakey_keystroke_bench
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tools/KeystrokeBench.cpp")
    target_link_libraries(chiakey_keystroke_bench PRIVATE chiakey_core)
    if(WIN32)
        target_link_libraries(chiakey_keystroke_bench PRIVATE psapi)
    endif()

    # Not a test: drives the engine for external fair-eval harnesses.
    add_executable(chiakey_commit
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tools/ChiaKeyCommit.cpp")
    target_link_libraries(chiakey_commit PRIVATE chiakey_core)
    set_target_properties(chiakey_commit PROPERTIES OUTPUT_NAME chiakey-commit)

    # Builds its own packages, so unlike the smoke test it needs no lexicon.
    add_executable(chiakey_lexicon_package_tests
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tests/LexiconPackageTests.cpp")
    target_link_libraries(chiakey_lexicon_package_tests PRIVATE
        chiakey_lexicon_download)
    # the internal header: the tests reach below the public API
    target_include_directories(chiakey_lexicon_package_tests PRIVATE
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source")
    add_test(NAME chiakey_lexicon_package
        COMMAND chiakey_lexicon_package_tests "${CMAKE_CURRENT_BINARY_DIR}")

    # Which lexicon a phrase editor reads; installs its own package too.
    add_executable(chiakey_editor_lexicon_tests
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tests/EditorLexiconTests.cpp")
    target_link_libraries(chiakey_editor_lexicon_tests PRIVATE chiakey_core)
    target_include_directories(chiakey_editor_lexicon_tests PRIVATE
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source")
    add_test(NAME chiakey_editor_lexicon
        COMMAND chiakey_editor_lexicon_tests "${CMAKE_CURRENT_BINARY_DIR}")

    # Reads sources of both hosts, so one platform's run covers them all.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME chiakey_smart_mandarin_settings
            COMMAND "${Python3_EXECUTABLE}"
                    "${CHIAKEY_ROOT}/Scripts/tests/test_smart_mandarin_settings.py")
    else()
        message(STATUS "Not registered, needs Python 3: chiakey_smart_mandarin_settings")
    endif()

    add_executable(chiakey_canned_messages_tests
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tests/CannedMessagesTests.cpp")
    target_link_libraries(chiakey_canned_messages_tests PRIVATE chiakey_core)
    add_test(NAME chiakey_canned_messages COMMAND chiakey_canned_messages_tests)

    if(EXISTS "${CHIAKEY_LEXICON_DATABASE}")
        # The engine learns into the writable path, so a leftover one would
        # make the run depend on the previous one.
        add_test(NAME chiakey_core_smoke_reset
            COMMAND "${CMAKE_COMMAND}" -E rm -rf
                    "${CMAKE_CURRENT_BINARY_DIR}/smoke-writable")
        set_tests_properties(chiakey_core_smoke_reset PROPERTIES
            FIXTURES_SETUP chiakey_core_smoke_writable)

        add_test(NAME chiakey_core_smoke
            COMMAND chiakey_core_smoke
                    "${CHIAKEY_ROOT}"
                    "${CMAKE_CURRENT_BINARY_DIR}/smoke-writable"
                    "${CHIAKEY_LEXICON_DATABASE}")
        set_tests_properties(chiakey_core_smoke PROPERTIES
            FIXTURES_REQUIRED chiakey_core_smoke_writable
            FIXTURES_SETUP chiakey_core_smoke_packages)

        # A Windows account with a Chinese name has one in every path the tool
        # is given. Installs the smoke test's package, probes included.
        set(profile "${CMAKE_CURRENT_BINARY_DIR}/smoke-writable/小明")
        add_test(NAME chiakey_lexicon_tool_profile
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${profile}/scratch")
        set_tests_properties(chiakey_lexicon_tool_profile PROPERTIES
            FIXTURES_REQUIRED chiakey_core_smoke_packages
            FIXTURES_SETUP chiakey_lexicon_tool_profile)
        add_test(NAME chiakey_lexicon_tool_non_ascii_path
            COMMAND chiakey_lexicon_package_tool install-dev
                    --root "${profile}/LexiconV2"
                    --from "${CMAKE_CURRENT_BINARY_DIR}/smoke-writable/dev-package"
                    --resources "${CHIAKEY_SOURCE}"
                    --scratch "${profile}/scratch")
        set_tests_properties(chiakey_lexicon_tool_non_ascii_path PROPERTIES
            FIXTURES_REQUIRED chiakey_lexicon_tool_profile)
    else()
        message(WARNING
            "ChiaKeySource.db not found, so the smoke test is built but not "
            "registered. It is not in git. On macOS, running "
            "Scripts/test-core-smoke.sh once downloads one into the cache this "
            "searches; otherwise pass -DCHIAKEY_LEXICON_DATABASE=<path>.")
    endif()
endif()

# --- engine tests ------------------------------------------------------------

# Off inside the TSF project: its release build also tests Win32, which no pull
# request does, so a failure there would first show up during a release.
option(CHIAKEY_ENGINE_TESTS "Build the engine tests in Frameworks/Senshu/Tests"
       ${PROJECT_IS_TOP_LEVEL})
if(BUILD_TESTING AND CHIAKEY_ENGINE_TESTS)
    set(SENSHU_DIR "${CHIAKEY_SOURCE}/Frameworks/Senshu")

    add_library(senshu_test_options INTERFACE)
    # The tests use assert(), which Release builds otherwise drop.
    target_compile_options(senshu_test_options INTERFACE
        $<IF:$<BOOL:${MSVC}>,/UNDEBUG,-UNDEBUG>)
    if(WIN32)
        target_link_libraries(senshu_test_options INTERFACE chiakey_core)
    else()
        # The system SQLite, as in the macOS app; chiakey_core brings the bundled one.
        find_package(SQLite3 REQUIRED)
        target_compile_features(senshu_test_options INTERFACE cxx_std_17)
        target_compile_definitions(senshu_test_options INTERFACE OV_USE_SQLITE)
        target_include_directories(senshu_test_options INTERFACE
            "$<$<BOOL:${APPLE}>:${CHIAKEY_SOURCE}/Frameworks/HeaderShims>"
            "${CHIAKEY_SOURCE}/Frameworks/OpenVanilla/Headers"
            "${CHIAKEY_SOURCE}/Frameworks/PlainVanilla/Headers"
            "${CHIAKEY_SOURCE}/Frameworks/Formosa/Headers"
            "${SENSHU_DIR}/Headers"
            "${CHIAKEY_SOURCE}/ModulePackages/OVIMMandarin")
        # CMake 4.3 deprecates the older of the two names.
        if(TARGET SQLite3::SQLite3)
            target_link_libraries(senshu_test_options INTERFACE SQLite3::SQLite3)
        else()
            target_link_libraries(senshu_test_options INTERFACE SQLite::SQLite3)
        endif()
    endif()

    function(add_senshu_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "SANITIZE" "" "")
        add_executable(${name} "${SENSHU_DIR}/Tests/${name}.cpp")
        target_link_libraries(${name} PRIVATE senshu_test_options)
        if(NOT WIN32)
            target_sources(${name} PRIVATE
                "${SENSHU_DIR}/Source/Node.cpp"
                "${CHIAKEY_SOURCE}/Frameworks/Formosa/Source/Mandarin.cpp")
        endif()
        if(arg_SANITIZE AND NOT MSVC)
            # Without no-recover, UBSan prints a finding and the test still passes.
            set(sanitize -fsanitize=address,undefined -fno-sanitize-recover=undefined)
            target_compile_options(${name} PRIVATE ${sanitize})
            target_link_options(${name} PRIVATE ${sanitize})
        endif()
        # Fixture names repeat between tests, so each gets a directory of its own.
        set(directory "${CMAKE_CURRENT_BINARY_DIR}/senshu-tests/${name}")
        file(MAKE_DIRECTORY "${directory}")
        add_test(NAME ${name} COMMAND ${name} "${directory}")
        set_tests_properties(${name} PROPERTIES TIMEOUT 120)
    endfunction()

    add_senshu_test(TestNode)
    add_senshu_test(TestGraphForcedBreak)
    add_senshu_test(TestGraphRemoveInsideWord)
    add_senshu_test(TestGraphBigramCandidates)
    add_senshu_test(TestGraphWalkRevisesEarlierText)
    add_senshu_test(TestGraphWalkReuse)
    add_senshu_test(TestTraditionalCandidateOrder)
    add_senshu_test(TestMandarinSyllable)
    add_senshu_test(TestLearningStore)
    add_senshu_test(TestLearnedPickSurvivesWalk)
    add_senshu_test(TestLearningReversal)
    add_senshu_test(TestRevisedWordCorrectionSticks)
    add_senshu_test(TestPhraseCompletion)
    add_senshu_test(TestBigramStore SANITIZE)
    add_senshu_test(TestLexiconV2 SANITIZE)
    add_senshu_test(TestContextStores SANITIZE)

    if(NOT WIN32)
        # unistd.h, and a SQLite newer than the bundled 3.6.11.
        add_senshu_test(TestUserPhraseImport)
        target_sources(TestUserPhraseImport PRIVATE
            "${CHIAKEY_SOURCE}/Frameworks/Minotaur/Source/Minotaur.cpp")
        target_include_directories(TestUserPhraseImport PRIVATE
            "${CHIAKEY_SOURCE}/Frameworks/Minotaur/Headers"
            "${SENSHU_DIR}/Source")
        # Lowered so the test can cross it without 192 MiB of hex.
        target_compile_definitions(TestUserPhraseImport PRIVATE
            SENSHU_MAX_LEARNING_BLOB_SIZE=65536UL)
        if(NOT APPLE)
            target_link_libraries(TestUserPhraseImport PRIVATE OpenSSL::Crypto)
        endif()
    endif()

    if(APPLE)
        # The typing logs exist only in macOS dev-install builds.
        foreach(name TestTypingRepair TestSentenceLog)
            add_senshu_test(${name})
            target_compile_definitions(${name} PRIVATE CHIAKEY_DEV_LOGGING=1)
        endforeach()
    else()
        message(STATUS "Not registered, macOS only: TestTypingRepair, TestSentenceLog")
    endif()
    if(WIN32)
        message(STATUS "Not registered, POSIX only: TestUserPhraseImport")
    endif()
endif()
