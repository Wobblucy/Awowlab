# awlui: AwowLab's UI kit on top of Dear ImGui. Design tokens, text styles,
# the widgets and components every panel uses, and shared formatting. Anything
# that decides how the UI looks or behaves lives here, along with thin
# wrappers for layout and keys, so panels need no ImGui calls of their own.
# Depends on ImGui and nothing else in the app.
add_library(awlui STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Colour.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ColourSwatch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Components.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Fields.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/FightRow.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Forms.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/GroupedList.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Icons.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Images.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Layout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Map.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/SpellIcons.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Ledger.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Sentences.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Text.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Timeline.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Theme.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Widgets.cpp
)

target_include_directories(awlui
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        # Debug capture builds only: the widgets name their items for the
        # capture mode's item log, which is compiled into the imgui target
        ${CMAKE_CURRENT_SOURCE_DIR}/../UIManager/include
)

target_link_libraries(awlui
    PUBLIC
        imgui
)
