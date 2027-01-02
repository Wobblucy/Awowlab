cmake_minimum_required(VERSION 3.12)
project(AwowLabTests LANGUAGES CXX)

# RapidJSON for the tests that include UnifiedSettings.
find_package(RapidJSON CONFIG REQUIRED)

# OpenSSL::Crypto, used by UnifiedSettings.
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)  # SpellNameDatabase reads spell_names.csv.gz

add_executable(tokenizer_tests
    tokenizer_tests.cpp
)

target_link_libraries(tokenizer_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
)

add_executable(parser_tests
    parser_tests.cpp
)

target_link_libraries(parser_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
)

add_executable(core_utility_tests
    core_utility_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/StringInterner.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/PhaseSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/BenchmarkStore.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/PhaseResolver.cpp
)

target_link_libraries(core_utility_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
)

# PhaseSettings serializes through RapidJSON
target_include_directories(core_utility_tests
    PRIVATE
        ${RAPIDJSON_INCLUDE_DIRS}
)

add_executable(parser_unit_tests
    parser_unit_tests.cpp
    power_reallog_test.cpp
)

target_link_libraries(parser_unit_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
)

# The [reallog] case reads a combat log from the local WoW install. It warns
# and skips when the path is not there, so the suite still runs on a machine
# without the game installed.
set(AWOWLAB_REAL_LOG "" CACHE FILEPATH "Combat log used by the [reallog] tests")
target_compile_definitions(parser_unit_tests
    PRIVATE
        REAL_LOG_PATH="${AWOWLAB_REAL_LOG}"
)

add_executable(parser_integration_tests
    parser_integration_tests.cpp
)

target_link_libraries(parser_integration_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
)

# parser_integration_tests opens testevents.txt by relative path.
add_custom_command(TARGET parser_integration_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/testevents.txt"
        "$<TARGET_FILE_DIR:parser_integration_tests>/testevents.txt"
    COMMENT "Copying testevents.txt to build directory"
)

add_executable(position_test
    position_test.cpp
)

target_link_libraries(position_test
    PRIVATE
        awowlab_lib
)

add_executable(database_tests
    # Paths are UTF-8 here too, as in the app
    ${CMAKE_SOURCE_DIR}/AwowLab/utf8.manifest
    database_tests.cpp
    database_regression_tests.cpp
    annotation_regression_tests.cpp
    custom_model_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Geometry/CustomModelLoader.cpp
    boss_ability_roles_tests.cpp
    spell_facts_tests.cpp
    energize_reallog_test.cpp
    resource_csv_test.cpp
    package_csv_test.cpp
    package_builder_test.cpp
    hostile_spell_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Core/HostileSpellCollector.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Core/SpellStateComputer.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Color/ActorColorGenerator.cpp
    spell_places_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/SpellPlaces.cpp
    boss_cast_filter_tests.cpp
    death_defensives_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/BossCastFilter.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/BossTimerSettings.cpp
    playalong_keybind_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/PlayAlong/PlayAlongKeybindSettings.cpp
    settings_key_test.cpp
    fight_plan_tests.cpp
    plan_file_tests.cpp
    plan_names_tests.cpp
    plan_from_pull_tests.cpp
    plan_sheet_tests.cpp
    plan_for_game_tests.cpp
    plan_shelf_tests.cpp
    plan_edit_tests.cpp
    boss_book_tests.cpp
    plan_rebuild_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Planner/BossBook.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/PreviewPack.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/PackWords.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Geometry/PackFile.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/FightPlan.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanFight.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanFile.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/NewPlan.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanFromPull.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanNames.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCasts.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCheck.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanDesk.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanEdit.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSpells.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSheet.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanShelf.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanAreas.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCrowds.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanDuties.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanPage.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanReminders.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanTake.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanForGame.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanLinks.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSlots.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCharacters.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSteps.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/WritePlan.cpp
    appearance_settings_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/SettingsExportManager.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/ExportableSettingsAdapters.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/SettingsBackup.cpp
    # The settings the export file carries, built here so the tests don't
    # pull the replay's UI out of UIManager's batches
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/ActorAppearanceSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/NameplateSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/FacingIndicatorSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/RaidFrameConfig.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/UI/SpellGroupSettings.cpp
    haste_buff_tests.cpp
    charge_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/SpellNameDatabase.cpp
    # The snapshot round trips and the trigger loader pull in AnnotationManager,
    # whose unity object includes UI code that reads localized strings.
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/LocalizationManager.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/StringInterner.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/MobWeightSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ColorUtils.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/UnifiedSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/Crypto.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/WclSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ExecutablePath.cpp
)

target_link_libraries(database_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
        GameFiles    # the recipes the planner reads a boss's abilities from
        OpenSSL::Crypto
        ZLIB::ZLIB  # SpellNameDatabase reads spell_names.csv.gz
        crypt32  # DPAPI wrapping of the WCL token (WclSettings.cpp)
)

target_compile_definitions(database_tests
    PRIVATE
        REAL_LOG_PATH="${AWOWLAB_REAL_LOG}"
        SPELL_NAMES_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data/spellnames"
        TEST_EVENTS_FILE="${CMAKE_CURRENT_SOURCE_DIR}/testevents.txt"
        PLANS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/plans"
        HASTE_BUFFS_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data"
        # The shipped map-note rules and the strings their sentences read
        TRIGGERS_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data/triggers"
        LANG_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data/lang"
)

target_include_directories(database_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab/Updater  # miniz.h, to read package zips back
)

target_include_directories(database_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab/Core
        ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils
        ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/include  # SpellPlaces, BossCastFilter
        ${RAPIDJSON_INCLUDE_DIRS}
        # Key constants for the Play Along keybinds; nothing calls into ImGui
        $<TARGET_PROPERTY:imgui,INTERFACE_INCLUDE_DIRECTORIES>
        $<TARGET_PROPERTY:tinyobjloader,INTERFACE_INCLUDE_DIRECTORIES>
)

# Benchmark comparison against a mentor log. The truncation arithmetic and
# the cadence heuristics can be wrong while still producing plausible numbers.
add_executable(benchmark_tests
    benchmark_tests.cpp
    benchmark_engine_tests.cpp
    benchmark_perf_tests.cpp
    localization_format_tests.cpp
    fight_index_tests.cpp
    setup_probe_tests.cpp
    cleanup_tests.cpp
    report_link_tests.cpp
    progress_report_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/FightIndex.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/Assignments.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/EncounterNorms.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/ProgressLogs.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/ProgressReader.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/ProgressReport.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/ProgressTrend.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/AssignedHits.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/PullFacts.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/RaidNote.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/ReportLink.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/SetupProbe.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/LastRaid.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Cleanup.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/LivePullBridge.cpp
    # LivePullBridge pulls in the tokenizer and OutputWriter, which need these
    # Core utilities - they are not part of awowlab_lib.
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/StringInterner.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/MobWeightSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ColorUtils.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/UnifiedSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/Crypto.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/WclSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ExecutablePath.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/MentorProfile.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/SpellClassification.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/ClassificationSuggester.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/BenchmarkEngine.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/ProfileExtractor.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/PhaseResolver.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/BenchmarkStore.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/PhaseSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/BenchmarkStore.cpp
)

target_link_libraries(benchmark_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
        OpenSSL::Crypto
        crypt32
)

target_include_directories(benchmark_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab
        ${CMAKE_SOURCE_DIR}/AwowLab/Core
        ${CMAKE_SOURCE_DIR}/AwowLab/Parser/Include
        ${RAPIDJSON_INCLUDE_DIRS}
)

# The gap and downtime checks read each cast's haste
target_compile_definitions(benchmark_tests
    PRIVATE
        HASTE_BUFFS_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data"
)

# The format tests read data/lang/*.csv.
add_custom_command(TARGET benchmark_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/AwowLab/data/lang"
        "$<TARGET_FILE_DIR:benchmark_tests>/data/lang"
    COMMENT "Copying language files for format checks"
)

# The perf cases re-parse a real log to time the live-pull path.
add_custom_command(TARGET benchmark_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/combat"
        "$<TARGET_FILE_DIR:benchmark_tests>/fixtures/combat"
    COMMENT "Copying combat fixtures for benchmark timings"
)

# The pet-attribution cases read a real log from fixtures/combat, which the
# tests open by relative path. Without this they fail on a missing file rather
# than on anything they actually assert.
add_custom_command(TARGET database_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/combat"
        "$<TARGET_FILE_DIR:database_tests>/fixtures/combat"
    COMMENT "Copying combat test fixtures to build directory"
)

# A DB2 column shift only shows up against the shipped spell_data_*.bin,
# which the fixture-based suites never load. Set AWOWLAB_E2E_LOG to a combat
# log to run these; without it they report as skipped.
add_executable(rollforward_e2e
    rollforward_e2e.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/StringInterner.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/MobWeightSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ColorUtils.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/UnifiedSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/Crypto.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/WclSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ExecutablePath.cpp
)

target_link_libraries(rollforward_e2e
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
        OpenSSL::Crypto
        crypt32
)

target_include_directories(rollforward_e2e
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab/Core
        ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils
        ${RAPIDJSON_INCLUDE_DIRS}
)

# Core utilities aren't part of awowlab_lib, so their sources are listed here.
add_executable(parity_tests
    parity/parity_tests.cpp
    parity/parity_test_helpers.cpp
    parity/wcl_resource_gear_test.cpp
    parity/wcl_actor_scope_test.cpp
    parity/wcl_baseline_live_test.cpp
    parity/wcl_dummy_zone_test.cpp
    parity/season_fights_test.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/SeasonEncounters.cpp
    parity/wcl_dummy_reset_test.cpp
    parity/wcl_point_cost_test.cpp
    parity/wcl_rankings_args_test.cpp
    parity/wcl_single_fight_test.cpp
    parity/press_groups_test.cpp
    parity/wcl_damaged_cache_test.cpp
    parity/role_survey_test.cpp
    parity/plan_from_pull_test.cpp  # hidden: plans made of cached fights
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Planner/BossBook.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Planner/PullGuide.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/PreviewPack.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/PackWords.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Geometry/PackFile.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Animation/ActorPositionInterpolator.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/FightPlan.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanFight.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/NewPlan.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanFromPull.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCasts.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCheck.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanEdit.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSpells.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSheet.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanAreas.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCrowds.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanDuties.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanPage.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanLinks.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSlots.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanCharacters.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/PlanSteps.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Plan/WritePlan.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/EncounterNorms.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Progress/PullFacts.cpp
    parity/wcl_import_events_test.cpp
    parity/wcl_map_notes_survey_test.cpp  # hidden: shipped map rules over cached fights
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/SpellClassification.cpp  # the role survey
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/ClassificationSuggester.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/ProfileExtractor.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/PhaseResolver.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/PhaseSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Benchmark/BenchmarkStore.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/HeroTalents.cpp  # the baseline test resolves a build's tree from its talents
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/StringInterner.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/MobWeightSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ColorUtils.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/UnifiedSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/WarcraftLogsSession.cpp  # the live actor-scope test drives it
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/LocalizationManager.cpp  # its progress messages
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/SpellNameDatabase.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/Crypto.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/WclSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ExecutablePath.cpp
)

target_link_libraries(parity_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
        warcraftlogs_manager
        GameFiles    # the recipes the planner reads a boss's abilities from
        OpenSSL::Crypto
        ZLIB::ZLIB  # SpellNameDatabase reads the gzipped names
        crypt32  # DPAPI wrapping of the WCL token (WclSettings.cpp)
)

# The cache-reading cases use the debug app's wcl_cache from this build tree.
# They warn and skip when it is missing, as it is on a fresh clone; point
# AWOWLAB_WCL_CACHE at another cache to run them anyway. The live cases write
# their packages under the build tree too.
set(AWOWLAB_WCL_CACHE "${CMAKE_BINARY_DIR}/AwowLab/Debug/wcl_cache"
    CACHE PATH "wcl_cache folder read by the parity tests")
target_compile_definitions(parity_tests
    PRIVATE
        WCL_CACHE_DIR="${AWOWLAB_WCL_CACHE}"
        PACKAGE_OUT_DIR="${CMAKE_BINARY_DIR}"
        SEASON_DATA_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data"
        SPELL_NAMES_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data/spellnames"
        HERO_TALENTS_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data"
        HASTE_BUFFS_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data"
        TRIGGERS_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data/triggers"
)

target_include_directories(parity_tests
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/parity
        ${CMAKE_SOURCE_DIR}/AwowLab/Updater  # miniz.h, to read package zips
        ${CMAKE_SOURCE_DIR}/AwowLab/warcraftlogs_manager/include
        ${CMAKE_SOURCE_DIR}/AwowLab/Core
        ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils
        ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/include  # the planner reads the pulls
        ${RAPIDJSON_INCLUDE_DIRS}
)

add_custom_command(TARGET parity_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/parity"
        "$<TARGET_FILE_DIR:parity_tests>/fixtures/parity"
    COMMENT "Copying parity test fixtures to build directory"
)

# Built for debug configurations only.
if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR NOT CMAKE_BUILD_TYPE)
    add_executable(fixture_generator
        parity/fixture_generator/main.cpp
        parity/fixture_generator/fixture_generator.cpp
        ${CMAKE_SOURCE_DIR}/AwowLab/Core/StringInterner.cpp
        ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ColorUtils.cpp
    )

    target_link_libraries(fixture_generator
        PRIVATE
            awowlab_lib
            warcraftlogs_manager
    )

    target_include_directories(fixture_generator
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/parity/fixture_generator
            ${CMAKE_SOURCE_DIR}/AwowLab/warcraftlogs_manager/include
            ${CMAKE_SOURCE_DIR}/AwowLab/Core
            ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils
    )
endif()

add_executable(livelog_scan_tests
    livelog_scan_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Overlay/LiveLogEvents.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Overlay/LiveLogSession.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Overlay/LiveCombatStats.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Overlay/ActiveLogWatcher.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/StringInterner.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/MobWeightSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ColorUtils.cpp
    # LiveCombatStats drives the stat databases, whose spell-GCD loader
    # reaches SettingsCache; pull in the settings sources the same way
    # database_tests does.
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/UnifiedSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/Crypto.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Settings/WclSettings.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ExecutablePath.cpp
)

target_compile_definitions(livelog_scan_tests
    PRIVATE
        TEST_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures"
)

target_link_libraries(livelog_scan_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
        OpenSSL::Crypto
        crypt32  # DPAPI wrapping of the WCL token (WclSettings.cpp)
)

target_include_directories(livelog_scan_tests
    PRIVATE
        ${RAPIDJSON_INCLUDE_DIRS}
)

target_include_directories(livelog_scan_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab
        ${CMAKE_SOURCE_DIR}/AwowLab/Core
        ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils
)

# Third-party, and built without our warning level as in Updater/CMakeLists.txt:
# a source file's settings only count in the folder they are given in
set_source_files_properties(${CMAKE_SOURCE_DIR}/AwowLab/Updater/miniz.c PROPERTIES COMPILE_FLAGS "/W0")

add_executable(updater_tests
    updater_tests.cpp
    updater_download_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/SignatureVerifier.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/ManifestParser.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/ReleaseChecks.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/PathValidator.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/HttpDownloader.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/ResumingDownload.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/FileReplacer.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/HashVerifier.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/ZipExtractor.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Updater/miniz.c
)

target_link_libraries(updater_tests
    PRIVATE
        Catch2::Catch2WithMain
        rapidjson
        awowlab_build_options  # Release signing key (awowlab.config.json)
        bcrypt
        crypt32
        winhttp
)

target_include_directories(updater_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab/Updater
        ${CMAKE_SOURCE_DIR}/AwowLab/Core  # CompareVersions.h
        ${CMAKE_CURRENT_SOURCE_DIR}
)

add_custom_command(TARGET updater_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/updater"
        "$<TARGET_FILE_DIR:updater_tests>/fixtures/updater"
    COMMENT "Copying updater test fixtures to build directory"
)

# Standalone: LocalizationManager only needs the standard library, so no
# awowlab_lib link (keeps the test build light)
add_executable(localization_tests
    localization_tests.cpp
    localization_specifier_tests.cpp
    shipped_csv_test.cpp
    spell_name_locale_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/LocalizationManager.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/SpellNameDatabase.cpp
)

target_link_libraries(localization_tests
    PRIVATE
        Catch2::Catch2WithMain
        ZLIB::ZLIB  # SpellNameDatabase reads spell_names.csv.gz
)

target_include_directories(localization_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab
        ${CMAKE_SOURCE_DIR}/AwowLab/Core
)

# Point the shipped-CSV test at the real language files in the source tree
target_compile_definitions(localization_tests
    PRIVATE
        LANG_DIR="${CMAKE_SOURCE_DIR}/AwowLab/data/lang"
        APP_SOURCE_DIR="${CMAKE_SOURCE_DIR}/AwowLab"
)

# ColorUtils isn't part of awowlab_lib, so its source is listed here.
add_executable(color_utils_tests
    color_utils_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils/ColorUtils.cpp
)

target_link_libraries(color_utils_tests
    PRIVATE
        Catch2::Catch2WithMain
        awowlab_lib
)

target_include_directories(color_utils_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab/Core
        ${CMAKE_SOURCE_DIR}/AwowLab/Core/Utils
)

add_executable(oauth_callback_tests
    oauth_callback_tests.cpp
)

target_include_directories(oauth_callback_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab/warcraftlogs_manager/include  # Auth/Site.h
)

target_link_libraries(oauth_callback_tests
    PRIVATE
        Catch2::Catch2WithMain
        warcraftlogs_http
)

target_compile_definitions(oauth_callback_tests
    PRIVATE
        _WIN32_WINNT=0x0A00
)

add_executable(update_check_tests
    update_check_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/UpdateCheck.cpp
)

target_include_directories(update_check_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab
)

target_link_libraries(update_check_tests
    PRIVATE
        Catch2::Catch2WithMain
        warcraftlogs_http
        awowlab_build_options  # the repository releases come from
)

# Replay-view logic that needs no GPU. Sources are pulled in one by one so
# the suite doesn't link the Vulkan renderer.
add_executable(render_logic_tests
    render_logic_tests.cpp
    ability_preview_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Playback/PlaybackController.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Geometry/BakedModelPack.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Geometry/PackFile.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/PreviewPack.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/EffectScene.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/CreatureLooks.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/CreatureMotion.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/AbilityPreview/NotePlays.cpp
)

target_link_libraries(render_logic_tests
    PRIVATE
        Catch2::Catch2WithMain
)

target_include_directories(render_logic_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/include
        ${CMAKE_SOURCE_DIR}/AwowLab
        ${CMAKE_SOURCE_DIR}/AwowLab/AnnotationManager/include
        ${RAPIDJSON_INCLUDE_DIRS}
        # Key constants only; nothing here calls into ImGui
        $<TARGET_PROPERTY:imgui,INTERFACE_INCLUDE_DIRECTORIES>
        # Headers only, for the icon text helpers' declarations
        $<TARGET_PROPERTY:awlui,INTERFACE_INCLUDE_DIRECTORIES>
)

# Reading and converting art from an installed game
add_executable(game_files_tests
    game_files_tests.cpp
)
target_link_libraries(game_files_tests PRIVATE Catch2::Catch2WithMain GameFiles ZLIB::ZLIB)
target_compile_definitions(game_files_tests PRIVATE AWOWLAB_SHIPPED_RECIPES="${CMAKE_SOURCE_DIR}/AwowLab/data/encounter_previews")

# Films of plans
add_executable(video_tests
    ${CMAKE_SOURCE_DIR}/AwowLab/utf8.manifest
    video_writer_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/Core/Video/VideoWriter.cpp
)
target_link_libraries(video_tests PRIVATE Catch2::Catch2WithMain)
target_include_directories(video_tests PRIVATE ${CMAKE_SOURCE_DIR}/AwowLab)

# The UI kit on its own: formatting and other helpers that need no window
add_executable(awlui_tests
    awlui_tests.cpp
    panel_column_tests.cpp
    floor_pen_tests.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Core/PanelColumn.cpp
    ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/src/Planner/FloorPen.cpp
)

target_link_libraries(awlui_tests
    PRIVATE
        Catch2::Catch2WithMain
        awlui
)

# Debug builds log every item drawn, so a test can click one by its label
target_include_directories(awlui_tests
    PRIVATE
        ${CMAKE_SOURCE_DIR}/AwowLab
        ${CMAKE_SOURCE_DIR}/AwowLab/UIManager/include
)

# UIManager builds these sources with its precompiled header, which keeps
# the standard library quiet; without it the spec name table trips C4244
# inside <utility>
if (MSVC)
    target_compile_options(render_logic_tests PRIVATE /external:anglebrackets /external:W0)
endif()

# Register the suites with CTest, so `ctest --test-dir <build> -C <config>` runs
# them all. Each runs from its own output folder: the fixtures are copied there
# and opened by relative path, so run from anywhere else they are not found.
# Suites that need local data or live WarcraftLogs access skip themselves.
foreach(suite
        tokenizer_tests parser_tests core_utility_tests parser_unit_tests
        parser_integration_tests position_test benchmark_tests
        rollforward_e2e parity_tests livelog_scan_tests updater_tests
        localization_tests color_utils_tests oauth_callback_tests update_check_tests
        render_logic_tests awlui_tests game_files_tests video_tests)
    add_test(NAME ${suite} COMMAND ${suite} WORKING_DIRECTORY $<TARGET_FILE_DIR:${suite}>)
    # Catch2's answer when every test that ran skipped itself
    set_tests_properties(${suite} PROPERTIES SKIP_RETURN_CODE 4)
endforeach()
set_tests_properties(position_test PROPERTIES SKIP_RETURN_CODE 77)

# The longest suite by far, in parts that run next to each other
set(database_parts 20)
math(EXPR last_part "${database_parts} - 1")
foreach(part RANGE ${last_part})
    add_test(NAME database_tests_${part} COMMAND database_tests --shard-count ${database_parts} --shard-index ${part}
             WORKING_DIRECTORY $<TARGET_FILE_DIR:database_tests>)
    set_tests_properties(database_tests_${part} PROPERTIES SKIP_RETURN_CODE 4)
endforeach()

# The data and release tools, and the game's addon (not in the public source).
# They run on made-up tables here: real exports are for docs/UPDATE-FLOW.md, step 7.
find_package(Python3 COMPONENTS Interpreter)
if (Python3_Interpreter_FOUND)
    foreach(script
            tools/release/test_release_tools.py
            tools/db2_extractor/test_haste_buffs.py
            tools/db2_extractor/test_talent_mapping_preserves.py
            tools/spell-data-generator/test_skilllineability_columns.py
            tools/spell-data-generator/test_class_spells.py
            tools/spell-data-generator/test_boss_rules.py
            tests/addon/test_addon.py)
        if (EXISTS ${CMAKE_SOURCE_DIR}/${script})
            get_filename_component(name ${script} NAME_WE)
            add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/${script}
                     WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
            set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "AWOWLAB_DB2_DIR=;PYTHONUTF8=1")
        endif()
    endforeach()
endif()

# Every test program reports a failed assert or abort on stderr and exits,
# rather than opening a dialog that waits for someone to close it.
get_property(test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(test_target ${test_targets})
    get_target_property(test_target_type ${test_target} TYPE)
    if(test_target_type STREQUAL "EXECUTABLE")
        target_sources(${test_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/NoErrorDialogs.cpp)
    endif()
endforeach()
