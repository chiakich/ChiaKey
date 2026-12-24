cmake_minimum_required(VERSION 3.21)

project(ChiaKeyWindowsTsf VERSION 2.1.0 LANGUAGES C CXX)

set(CHIAKEY_PRERELEASE "" CACHE STRING "Release suffix, e.g. beta.1")
set(CHIAKEY_DISPLAY_VERSION "${PROJECT_VERSION}")
if(CHIAKEY_PRERELEASE)
    string(APPEND CHIAKEY_DISPLAY_VERSION "-${CHIAKEY_PRERELEASE}")
endif()

if(NOT WIN32)
    message(FATAL_ERROR "The Windows TSF front end can only be built on Windows.")
endif()

# The TIP is loaded into every process that types, so it cannot depend on an
# installed VC redist; the core has to use the same runtime.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(CTest)

get_filename_component(CHIAKEY_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
get_filename_component(CHIAKEY_ROOT "${CHIAKEY_SOURCE}/.." ABSOLUTE)
add_subdirectory("${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore" core)
# The V2 lexicon updater, shipped next to ChiaKeySettings.exe, which runs it.
set_target_properties(chiakey_lexicon_package_tool PROPERTIES
    OUTPUT_NAME LexiconPackageTool
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(chiakey_lexicon_package_tool PRIVATE
    CHIAKEY_VERSION_STRING="${CHIAKEY_DISPLAY_VERSION}")

add_library(chiakey_tsf_engine STATIC
    ChiaKeyEngine.cpp
    Diagnostics.cpp
    FrontendBehavior.cpp
    SharedState.cpp
    OutputFilter.cpp
    "${CHIAKEY_SOURCE}/ModulePackages/OVOFHanConvert/TaiwanToSimplified.cpp"
)
target_include_directories(chiakey_tsf_engine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CHIAKEY_SOURCE}/ModulePackages/OVOFFullWidthCharacter")
target_include_directories(chiakey_tsf_engine PRIVATE "${CHIAKEY_SOURCE}/ModulePackages/OVOFHanConvert")
target_link_libraries(chiakey_tsf_engine PUBLIC chiakey_core advapi32 ole32 shell32 user32 winmm)

add_executable(ChiaKeyStateHost WIN32 StateHost.cpp)
target_compile_options(ChiaKeyStateHost PRIVATE /W4 /permissive-)
target_link_libraries(ChiaKeyStateHost PRIVATE chiakey_tsf_engine)

# TIP icons use Icons/*.svg; the settings/installer icon uses the Mac app artwork.
set(CHIAKEY_ICON_DIR "${CMAKE_CURRENT_BINARY_DIR}/icons")
set(CHIAKEY_ICON_RESOURCES
    "IDI_CHIAKEY:badge"
    "IDI_CHINESE:chinese-on-light" "IDI_CHINESE_DARK:chinese-on-dark"
    "IDI_ENGLISH:english-on-light" "IDI_ENGLISH_DARK:english-on-dark"
    "IDI_FULL_WIDTH:full-on-light" "IDI_FULL_WIDTH_DARK:full-on-dark"
    "IDI_HALF_WIDTH:half-on-light" "IDI_HALF_WIDTH_DARK:half-on-dark"
    "IDI_ZHUYIN:zhuyin-on-light" "IDI_ZHUYIN_DARK:zhuyin-on-dark"
    "IDI_CANGJIE:cangjie-on-light" "IDI_CANGJIE_DARK:cangjie-on-dark"
    "IDI_SIMPLEX:simplex-on-light" "IDI_SIMPLEX_DARK:simplex-on-dark")
set(CHIAKEY_ICON_FILES)
list(APPEND CHIAKEY_ICON_FILES "${CHIAKEY_ICON_DIR}/app.ico" "${CHIAKEY_ICON_DIR}/phrase-editor.ico")
set(CHIAKEY_PHRASE_ICON "${CHIAKEY_SOURCE}/Utilities/PhraseEditor/OSX/Images/PhraseEditor.icns")
set(CHIAKEY_APP_ICON "${CHIAKEY_SOURCE}/Loaders/OSX-IMK/Images/ChiaKey.icns")
file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/IconIds.h" icon_ids_path)
string(REPLACE "\\" "\\\\" icon_ids_path "${icon_ids_path}")
set(CHIAKEY_ICON_RC "#include \"${icon_ids_path}\"\n")
foreach(entry IN LISTS CHIAKEY_ICON_RESOURCES)
    string(REPLACE ":" ";" entry "${entry}")
    list(GET entry 0 icon_id)
    list(GET entry 1 icon_name)
    list(APPEND CHIAKEY_ICON_FILES "${CHIAKEY_ICON_DIR}/${icon_name}.ico")
    file(TO_NATIVE_PATH "${CHIAKEY_ICON_DIR}/${icon_name}.ico" icon_path)
    string(REPLACE "\\" "\\\\" icon_path "${icon_path}")
    string(APPEND CHIAKEY_ICON_RC "${icon_id} ICON \"${icon_path}\"\n")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ChiaKeyIcons.rc"
     CONTENT "${CHIAKEY_ICON_RC}" @ONLY)
file(GLOB CHIAKEY_ICON_SVGS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Icons/*.svg")
add_custom_command(
    OUTPUT ${CHIAKEY_ICON_FILES}
    COMMAND powershell -NoProfile -STA -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/Icons/build-icons.ps1"
            -SvgDir "${CMAKE_CURRENT_SOURCE_DIR}/Icons" -OutDir "${CHIAKEY_ICON_DIR}"
            -AppIconPath "${CHIAKEY_APP_ICON}" -PhraseIconPath "${CHIAKEY_PHRASE_ICON}"
    DEPENDS ${CHIAKEY_ICON_SVGS} "${CMAKE_CURRENT_SOURCE_DIR}/Icons/build-icons.ps1" "${CHIAKEY_APP_ICON}" "${CHIAKEY_PHRASE_ICON}"
    COMMENT "Building the TIP icons from Icons/*.svg"
    VERBATIM)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/ChiaKeyIcons.rc" PROPERTIES
    OBJECT_DEPENDS "${CHIAKEY_ICON_FILES}")

add_library(ChiaKeyTsf SHARED
    CandidateStyle.cpp
    CandidateWindow.cpp
    ComServer.cpp
    ReloadableTextService.cpp
    LangBarButton.cpp
    PhraseEditorExports.cpp
    SymbolWindow.cpp
    PunctuationKeyboard.cpp
    NotificationWindow.cpp
    TextService.cpp
    UIElement.cpp
    ChiaKeyTsf.rc
    "${CMAKE_CURRENT_BINARY_DIR}/ChiaKeyIcons.rc"
    ${CHIAKEY_ICON_FILES}
    ChiaKeyTsf.def
)
target_compile_definitions(ChiaKeyTsf PRIVATE
    CHIAKEY_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    CHIAKEY_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    CHIAKEY_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    CHIAKEY_VERSION_STRING="${CHIAKEY_DISPLAY_VERSION}"
)
target_compile_options(ChiaKeyTsf PRIVATE /W4 /permissive-)
target_link_libraries(ChiaKeyTsf PRIVATE chiakey_tsf_engine comctl32 gdi32 msimg32 oleaut32 user32
                                         uuid uxtheme)
set_target_properties(ChiaKeyTsf PROPERTIES PREFIX "")

# ARM64 Windows: native and emulated x64 applications share one COM registration, so this
# build is ChiaKeyTsfArm64.dll, the x64 build ships beside it as ChiaKeyTsfX64.dll, and
# ChiaKeyTsf.dll is an ARM64X forwarder that sends each to its own (ComServer.cpp,
# ComServerPath). Building it needs the ARM64EC tools as well as the ARM64 ones.
string(TOUPPER "${CMAKE_VS_PLATFORM_NAME}" chiakey_vs_platform)
if(chiakey_vs_platform STREQUAL "ARM64")
    set_target_properties(ChiaKeyTsf PROPERTIES OUTPUT_NAME ChiaKeyTsfArm64)
    # the forwarder .def files below are written at configure time
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ChiaKeyTsf.def)
    file(STRINGS ChiaKeyTsf.def definitions)
    set(arm64_exports "EXPORTS\n")
    set(x64_exports "EXPORTS\n")
    foreach(line IN LISTS definitions)
        # link drops a forwarded export marked PRIVATE, so none is (warning LNK4104)
        if(line MATCHES "^[ \t]+([A-Za-z0-9_]+)")
            string(APPEND arm64_exports "    ${CMAKE_MATCH_1}=ChiaKeyTsfArm64.${CMAKE_MATCH_1}\n")
            string(APPEND x64_exports "    ${CMAKE_MATCH_1}=ChiaKeyTsfX64.${CMAKE_MATCH_1}\n")
        endif()
    endforeach()
    set(forwarder_dir "${CMAKE_CURRENT_BINARY_DIR}/forwarder")
    file(WRITE "${forwarder_dir}/arm64.def" "${arm64_exports}")
    file(WRITE "${forwarder_dir}/x64.def" "${x64_exports}")
    file(WRITE "${forwarder_dir}/empty.c" "/* a pure forwarder has no code */\n")
    set(forwarder "$<TARGET_FILE_DIR:ChiaKeyTsf>/ChiaKeyTsf.dll")
    # LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR: the targets load from the forwarder's own folder,
    # which an AppContainer (Start search, Settings) otherwise does not search
    add_custom_command(
        OUTPUT "${forwarder_dir}/ChiaKeyTsf.dll"
        COMMAND "${CMAKE_C_COMPILER}" /nologo /c /Zl /GS- "/Fo${forwarder_dir}/empty_arm64.obj" "${forwarder_dir}/empty.c"
        COMMAND "${CMAKE_C_COMPILER}" /nologo /c /Zl /GS- /arm64EC "/Fo${forwarder_dir}/empty_x64.obj" "${forwarder_dir}/empty.c"
        # the forwarded exports resolve against import libraries of the two targets
        COMMAND "${CMAKE_LINKER}" /lib /nologo /machine:arm64 /ignore:4104 "/def:${forwarder_dir}/arm64.def"
                "/out:${forwarder_dir}/ChiaKeyTsfArm64.lib"
        COMMAND "${CMAKE_LINKER}" /lib /nologo /machine:x64 /ignore:4104 "/def:${forwarder_dir}/x64.def"
                "/out:${forwarder_dir}/ChiaKeyTsfX64.lib"
        COMMAND "${CMAKE_LINKER}" /nologo /dll /noentry /machine:arm64x /DEPENDENTLOADFLAG:0x100 /ignore:4104
                "/defArm64Native:${forwarder_dir}/arm64.def" "/def:${forwarder_dir}/x64.def"
                "${forwarder_dir}/empty_arm64.obj" "${forwarder_dir}/empty_x64.obj"
                "${forwarder_dir}/ChiaKeyTsfArm64.lib" "${forwarder_dir}/ChiaKeyTsfX64.lib"
                "/out:${forwarder_dir}/ChiaKeyTsf.dll"
        DEPENDS ChiaKeyTsf.def
        WORKING_DIRECTORY "${forwarder_dir}"
        COMMENT "Linking the ARM64X forwarder ChiaKeyTsf.dll"
        VERBATIM)
    add_custom_target(ChiaKeyTsfForwarder ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${forwarder_dir}/ChiaKeyTsf.dll" "${forwarder}"
        DEPENDS "${forwarder_dir}/ChiaKeyTsf.dll" VERBATIM)
    add_dependencies(ChiaKeyTsfForwarder ChiaKeyTsf)
endif()

# the package's lexicon.db, with bigrams.ckb beside it: the DLL's bundled lexicon;
# a format 3 package also has its context stores there
get_filename_component(CHIAKEY_LEXICON_PACKAGE "${CHIAKEY_LEXICON_DATABASE}" DIRECTORY)
if(EXISTS "${CHIAKEY_LEXICON_DATABASE}" AND EXISTS "${CHIAKEY_LEXICON_PACKAGE}/bigrams.ckb")
    set(CHIAKEY_LEXICON_PACKAGE_FILES "${CHIAKEY_LEXICON_DATABASE}" "${CHIAKEY_LEXICON_PACKAGE}/bigrams.ckb")
    foreach(store chars.ckc trigrams.ckt)
        if(EXISTS "${CHIAKEY_LEXICON_PACKAGE}/${store}")
            list(APPEND CHIAKEY_LEXICON_PACKAGE_FILES "${CHIAKEY_LEXICON_PACKAGE}/${store}")
        endif()
    endforeach()
    add_custom_command(TARGET ChiaKeyTsf POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:ChiaKeyTsf>/LexiconV2"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                ${CHIAKEY_LEXICON_PACKAGE_FILES}
                "$<TARGET_FILE_DIR:ChiaKeyTsf>/LexiconV2"
        VERBATIM)
else()
    message(WARNING "CHIAKEY_LEXICON_DATABASE is not a V2 package's lexicon.db: the "
                    "package has to be copied into LexiconV2 next to ChiaKeyTsf.dll by hand.")
endif()

# Every Windows 10 and 11 has .NET Framework 4.8 and its C# 5 compiler, so the
# settings app needs neither a .NET SDK nor a runtime installer.
find_program(CHIAKEY_CSC csc
    PATHS "$ENV{WINDIR}/Microsoft.NET/Framework64/v4.0.30319"
          "$ENV{WINDIR}/Microsoft.NET/Framework/v4.0.30319"
    NO_DEFAULT_PATH)
if(CHIAKEY_CSC)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(CHIAKEY_MANAGED_PLATFORM x64)
    else()
        set(CHIAKEY_MANAGED_PLATFORM x86)
    endif()
    include(WebView2.cmake)
    set(CHIAKEY_SETTINGS_EXE "${CMAKE_CURRENT_BINARY_DIR}/ChiaKeySettings.exe")
    configure_file(Settings/AssemblyInfo.cs.in "${CMAKE_CURRENT_BINARY_DIR}/AssemblyInfo.cs" @ONLY)
    set(CHIAKEY_SETTINGS_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/Plist.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/Ui.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/DictionaryQuery.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/DictionaryForm.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/SettingsForm.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/PreferenceLayout.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/WindowPlacement.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/PhraseEditor.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/UpdateService.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/Settings/UpdatePane.cs"
        "${CMAKE_CURRENT_BINARY_DIR}/AssemblyInfo.cs")
    set(CHIAKEY_SETTINGS_ICONS "${CHIAKEY_SOURCE}/PreferenceApplications/OSX/Images")
    set(CHIAKEY_WEBVIEW2_ARGUMENTS)
    foreach(assembly Core WinForms)
        file(TO_NATIVE_PATH "${CHIAKEY_WEBVIEW2_DIR}/lib/net462/Microsoft.Web.WebView2.${assembly}.dll" webview_reference)
        list(APPEND CHIAKEY_WEBVIEW2_ARGUMENTS "/r:${webview_reference}")
    endforeach()
    # csc reads forward slashes as option prefixes, so every path goes native
    set(CHIAKEY_SETTINGS_ARGUMENTS)
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/UiStrings.xml" ui_resource_path)
    list(APPEND CHIAKEY_SETTINGS_ARGUMENTS "/resource:${ui_resource_path},UiStrings.xml")
    foreach(icon general phonetic cangjie simplex generic phrase plugin update)
        file(TO_NATIVE_PATH "${CHIAKEY_SETTINGS_ICONS}/${icon}.tiff" icon_path)
        list(APPEND CHIAKEY_SETTINGS_ARGUMENTS "/resource:${icon_path},${icon}.tiff")
    endforeach()
    # Yahoo! KeyKey's phrase editor toolbar
    set(CHIAKEY_SETTINGS_IMAGES)
    foreach(image add remove editPhrase editReading)
        set(image_source "${CMAKE_CURRENT_SOURCE_DIR}/Settings/Images/${image}.ico")
        list(APPEND CHIAKEY_SETTINGS_IMAGES "${image_source}")
        file(TO_NATIVE_PATH "${image_source}" image_path)
        list(APPEND CHIAKEY_SETTINGS_ARGUMENTS "/resource:${image_path},${image}.ico")
    endforeach()
    foreach(source IN LISTS CHIAKEY_SETTINGS_SOURCES)
        file(TO_NATIVE_PATH "${source}" source_path)
        list(APPEND CHIAKEY_SETTINGS_ARGUMENTS "${source_path}")
    endforeach()
    file(TO_NATIVE_PATH "${CHIAKEY_SETTINGS_EXE}" settings_exe_path)
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/ChiaKeySettings.manifest"
         settings_manifest_path)
    file(TO_NATIVE_PATH "${CHIAKEY_ICON_DIR}/app.ico" settings_icon_path)
    # Load the window icon from the assembly, avoiding the shell's icon cache.
    file(TO_NATIVE_PATH "${CHIAKEY_ICON_DIR}/phrase-editor.ico" phrase_icon_path)
    list(APPEND CHIAKEY_SETTINGS_ARGUMENTS "/resource:${phrase_icon_path},phrase-editor.ico")
    list(APPEND CHIAKEY_SETTINGS_ARGUMENTS "/resource:${settings_icon_path},app.ico")
    add_custom_command(
        OUTPUT "${CHIAKEY_SETTINGS_EXE}"
        # the LIB that vcvars sets lists MSVC folders csc warns about
        COMMAND "${CMAKE_COMMAND}" -E env --unset=LIB
                "${CHIAKEY_CSC}" /nologo /target:winexe /optimize+ /utf8output
                "/platform:${CHIAKEY_MANAGED_PLATFORM}"
                "/out:${settings_exe_path}" "/win32manifest:${settings_manifest_path}"
                "/win32icon:${settings_icon_path}"
                /r:System.dll /r:System.Core.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll /r:System.Xml.dll
                /r:System.Web.Extensions.dll
                ${CHIAKEY_WEBVIEW2_ARGUMENTS} ${CHIAKEY_SETTINGS_ARGUMENTS}
        DEPENDS ${CHIAKEY_SETTINGS_SOURCES} ${CHIAKEY_SETTINGS_IMAGES} Settings/UiStrings.xml
                "${CMAKE_CURRENT_SOURCE_DIR}/Settings/ChiaKeySettings.manifest"
                "${CHIAKEY_ICON_DIR}/app.ico" "${CHIAKEY_ICON_DIR}/phrase-editor.ico"
        COMMENT "Compiling ChiaKeySettings.exe"
        VERBATIM)
    add_custom_target(ChiaKeySettings ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CHIAKEY_ICON_DIR}/phrase-editor.ico"
                "$<TARGET_FILE_DIR:ChiaKeyTsf>/phrase-editor.ico"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${CHIAKEY_WEBVIEW2_FILES}
                "$<TARGET_FILE_DIR:ChiaKeyTsf>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CHIAKEY_WEBVIEW2_DIR}/LICENSE.txt"
                "$<TARGET_FILE_DIR:ChiaKeyTsf>/WebView2-LICENSE.txt"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CHIAKEY_SETTINGS_EXE}"
                "$<TARGET_FILE_DIR:ChiaKeyTsf>/ChiaKeySettings.exe"
        DEPENDS "${CHIAKEY_SETTINGS_EXE}"
        VERBATIM)
    add_dependencies(ChiaKeySettings ChiaKeyTsf)
    if(BUILD_TESTING AND EXISTS "${CHIAKEY_LEXICON_DATABASE}")
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_BINARY_DIR}/ChiaKeyUpdateTests.exe" update_tests_exe)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/Plist.cs" update_tests_plist)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/UpdateService.cs" update_tests_service)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/UpdateTests.cs" update_tests_source)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/Ui.cs" update_tests_ui)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/DictionaryQuery.cs" update_tests_dictionary)
        add_custom_command(
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ChiaKeyUpdateTests.exe"
            COMMAND "${CMAKE_COMMAND}" -E env --unset=LIB "${CHIAKEY_CSC}" /nologo /utf8output
                    /target:exe "/out:${update_tests_exe}" /r:System.dll /r:System.Core.dll /r:System.Xml.dll
                    "/platform:${CHIAKEY_MANAGED_PLATFORM}"
                    /r:System.Windows.Forms.dll /r:System.Web.Extensions.dll
                    "/resource:${ui_resource_path},UiStrings.xml" "${update_tests_ui}"
                    "${update_tests_plist}" "${update_tests_service}" "${update_tests_source}" "${update_tests_dictionary}"
            DEPENDS Settings/Plist.cs Settings/UpdateService.cs Settings/UpdateTests.cs Settings/Ui.cs Settings/UiStrings.xml Settings/DictionaryQuery.cs
            VERBATIM)
        add_custom_target(ChiaKeyUpdateTests ALL
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${CMAKE_CURRENT_BINARY_DIR}/ChiaKeyUpdateTests.exe"
                    "$<TARGET_FILE_DIR:ChiaKeyTsf>/ChiaKeyUpdateTests.exe"
            DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/ChiaKeyUpdateTests.exe" ChiaKeyTsf
            VERBATIM)
        add_test(NAME chiakey_windows_updates
            COMMAND "$<TARGET_FILE_DIR:ChiaKeyTsf>/ChiaKeyUpdateTests.exe"
                    "${CMAKE_CURRENT_BINARY_DIR}")
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_BINARY_DIR}/PreferenceLayoutTests.exe" layout_tests_exe)
        file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Settings/PreferenceLayoutTests.cs" layout_tests_source)
        add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/PreferenceLayoutTests.exe"
            COMMAND "${CMAKE_COMMAND}" -E env --unset=LIB
                "${CHIAKEY_CSC}" /nologo /target:exe /utf8output "/platform:${CHIAKEY_MANAGED_PLATFORM}"
                "/out:${layout_tests_exe}" /r:System.dll /r:System.Drawing.dll
                /r:System.Windows.Forms.dll "${layout_tests_source}"
            DEPENDS Settings/PreferenceLayoutTests.cs VERBATIM)
        add_custom_target(ChiaKeyPreferenceLayoutTests ALL
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${CMAKE_CURRENT_BINARY_DIR}/PreferenceLayoutTests.exe"
                "$<TARGET_FILE_DIR:ChiaKeyTsf>/PreferenceLayoutTests.exe"
            DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/PreferenceLayoutTests.exe" ChiaKeySettings VERBATIM)
        foreach(language zh-TW zh-CN en)
            add_test(NAME "chiakey_preferences_layout_${language}"
                COMMAND "$<TARGET_FILE_DIR:ChiaKeyTsf>/PreferenceLayoutTests.exe"
                    "$<TARGET_FILE_DIR:ChiaKeyTsf>/ChiaKeySettings.exe" "${language}")
            set_tests_properties("chiakey_preferences_layout_${language}" PROPERTIES TIMEOUT 180)
        endforeach()
    endif()
else()
    message(WARNING "csc.exe from .NET Framework 4 not found: ChiaKeySettings.exe is not built.")
endif()

if(BUILD_TESTING)
    foreach(version 1 2)
        add_library(chiakey_reload_backend_${version} SHARED ReloadTestBackend.cpp ReloadTestBackend.def)
        # Production updates have the same DLL basename in different version
        # directories. Exercise that loader-cache case, not just unique names.
        set_target_properties(chiakey_reload_backend_${version} PROPERTIES
            OUTPUT_NAME ChiaKeyTsf
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/reload-v${version}"
            ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/reload-v${version}")
        target_compile_definitions(chiakey_reload_backend_${version} PRIVATE TEST_BACKEND_VERSION=${version})
        target_compile_features(chiakey_reload_backend_${version} PRIVATE cxx_std_17)
        target_compile_options(chiakey_reload_backend_${version} PRIVATE /W4 /permissive- /utf-8)
        target_link_libraries(chiakey_reload_backend_${version} PRIVATE oleaut32 uuid)
    endforeach()
    add_executable(chiakey_reload_test ReloadTest.cpp)
    target_compile_features(chiakey_reload_test PRIVATE cxx_std_17)
    target_compile_options(chiakey_reload_test PRIVATE /W4 /permissive- /utf-8)
    target_link_libraries(chiakey_reload_test PRIVATE advapi32 ole32 user32 uuid)
    add_dependencies(chiakey_reload_test ChiaKeyTsf chiakey_reload_backend_1 chiakey_reload_backend_2)
    add_test(NAME chiakey_windows_reload COMMAND chiakey_reload_test
        "$<TARGET_FILE:ChiaKeyTsf>" "$<TARGET_FILE:chiakey_reload_backend_1>"
        "$<TARGET_FILE:chiakey_reload_backend_2>")
    set_tests_properties(chiakey_windows_reload PROPERTIES TIMEOUT 60)
    add_test(NAME chiakey_windows_reload_forwarded COMMAND chiakey_reload_test --forwarded
        "$<TARGET_FILE:ChiaKeyTsf>" "$<TARGET_FILE:chiakey_reload_backend_1>"
        "$<TARGET_FILE:chiakey_reload_backend_2>")
    set_tests_properties(chiakey_windows_reload_forwarded PROPERTIES TIMEOUT 60)
    add_executable(chiakey_phrase_completion_test
        "${CHIAKEY_SOURCE}/Frameworks/Senshu/Tests/TestPhraseCompletion.cpp")
    target_include_directories(chiakey_phrase_completion_test PRIVATE
        "${CHIAKEY_SOURCE}/ModulePackages/OVIMMandarin")
    target_link_libraries(chiakey_phrase_completion_test PRIVATE chiakey_core)
    add_test(NAME chiakey_phrase_completion COMMAND chiakey_phrase_completion_test)
    add_executable(chiakey_tsf_focus_test
        TextServiceFocusTest.cpp TextService.cpp LangBarButton.cpp CandidateWindow.cpp CandidateStyle.cpp
        SymbolWindow.cpp PunctuationKeyboard.cpp NotificationWindow.cpp UIElement.cpp)
    target_compile_options(chiakey_tsf_focus_test PRIVATE /W4 /permissive-)
    target_link_libraries(chiakey_tsf_focus_test PRIVATE chiakey_tsf_engine
        comctl32 gdi32 msimg32 oleaut32 user32 uuid uxtheme)
    add_test(NAME chiakey_tsf_document_focus COMMAND chiakey_tsf_focus_test)
    add_executable(chiakey_langbar_theme_test
        LangBarThemeTest.cpp TextService.cpp LangBarButton.cpp CandidateWindow.cpp CandidateStyle.cpp
        SymbolWindow.cpp PunctuationKeyboard.cpp NotificationWindow.cpp UIElement.cpp)
    target_compile_options(chiakey_langbar_theme_test PRIVATE /W4 /permissive-)
    target_link_libraries(chiakey_langbar_theme_test PRIVATE chiakey_tsf_engine
        comctl32 gdi32 msimg32 oleaut32 user32 uuid uxtheme)
    add_dependencies(chiakey_langbar_theme_test ChiaKeyTsf)
    add_test(NAME chiakey_langbar_theme COMMAND chiakey_langbar_theme_test "$<TARGET_FILE:ChiaKeyTsf>")
    add_executable(chiakey_ui_element_test UIElementTest.cpp UIElement.cpp)
    target_compile_features(chiakey_ui_element_test PRIVATE cxx_std_17)
    target_compile_definitions(chiakey_ui_element_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(chiakey_ui_element_test PRIVATE /W4 /permissive-)
    target_link_libraries(chiakey_ui_element_test PRIVATE oleaut32 uuid)
    add_test(NAME chiakey_game_ui_elements COMMAND chiakey_ui_element_test)
    add_executable(chiakey_candidate_style_test CandidateStyleTest.cpp CandidateStyle.cpp)
    target_compile_features(chiakey_candidate_style_test PRIVATE cxx_std_17)
    target_compile_definitions(chiakey_candidate_style_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(chiakey_candidate_style_test PRIVATE /W4 /permissive-)
    add_test(NAME chiakey_candidate_style COMMAND chiakey_candidate_style_test)
endif()

if(BUILD_TESTING AND EXISTS "${CHIAKEY_LEXICON_DATABASE}")
    add_executable(chiakey_tsf_engine_test EngineTest.cpp)
    target_compile_options(chiakey_tsf_engine_test PRIVATE /W4 /permissive-)
    target_link_libraries(chiakey_tsf_engine_test PRIVATE chiakey_tsf_engine)
    # LexiconPackageFixture turns a V1 source lexicon into the bundled package
    target_include_directories(chiakey_tsf_engine_test PRIVATE
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Tests"
        "${CHIAKEY_SOURCE}/Frameworks/ChiaKeyCore/Source")
    add_dependencies(chiakey_tsf_engine_test ChiaKeyStateHost)

    add_test(NAME chiakey_tsf_engine_reset
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${CMAKE_CURRENT_BINARY_DIR}/tsf-writable")
    set_tests_properties(chiakey_tsf_engine_reset PROPERTIES
        FIXTURES_SETUP chiakey_tsf_writable)
    add_test(NAME chiakey_tsf_engine
        COMMAND chiakey_tsf_engine_test
                "${CHIAKEY_SOURCE}"
                "${CMAKE_CURRENT_BINARY_DIR}/tsf-writable"
                "${CHIAKEY_LEXICON_DATABASE}")
    set_tests_properties(chiakey_tsf_engine PROPERTIES
        FIXTURES_REQUIRED chiakey_tsf_writable)
endif()
