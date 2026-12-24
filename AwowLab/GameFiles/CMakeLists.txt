cmake_minimum_required(VERSION 3.12)
project(GameFiles LANGUAGES CXX)

# Reads art out of an installed World of Warcraft. No UI and no renderer, so the
# preview, the replay and the tests can all use it.
add_library(GameFiles STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/CascStorage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ArtConverter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ArtExtractor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ArtSetup.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/SpellNames.cpp
)
target_include_directories(GameFiles PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(GameFiles PRIVATE OpenSSL::Crypto ZLIB::ZLIB)
