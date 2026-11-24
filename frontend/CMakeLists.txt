# Echo: Dashboard and emulator combined in a single SDL3 app.
# Included via add_subdirectory(frontend) from the repo root.
# Standard, build type, and CMAKE_PREFIX_PATH are inherited from the root.

find_package(SDL3 REQUIRED CONFIG)
find_package(SDL3_ttf REQUIRED CONFIG)
find_package(SDL3_image REQUIRED)

add_executable(Echo
    src/main.cpp

    src/app/App.cpp
    src/app/BootIntro.cpp
    src/app/ControlCenterOverlay.cpp
    src/app/Dashboard.cpp
    src/app/FocusManager.cpp
    src/app/GameAudio.cpp
    src/app/GameSession.cpp
    src/app/OptionsMenu.cpp
    src/app/PlayHistory.cpp
    src/app/Preferences.cpp
    src/app/SaveStore.cpp
    src/app/SdlRuntime.cpp
    src/app/UserData.cpp

    src/gfx/GameView.cpp
    src/gfx/GPUTexture.cpp
    src/gfx/Renderer.cpp

    src/input/ControllerInput.cpp
    src/input/GuideButton.cpp

    src/library/DiscReader.cpp
    src/library/GameDatabase.cpp
    src/library/GameLibrary.cpp
    src/library/GameScanner.cpp

    src/ui/components/ControlCenter.cpp
    src/ui/components/GameBackground.cpp
    src/ui/components/NavBar.cpp
    src/ui/components/ScreenFade.cpp
    src/ui/components/TabFader.cpp

    src/ui/layouts/CollectionGrid.cpp
    src/ui/layouts/RecentlyPlayedRow.cpp
    src/ui/layouts/WidgetRow.cpp
    
    src/ui/screens/CrashScreen.cpp
    src/ui/screens/EmptyState.cpp
    
    src/ui/tiles/CircleIconTile.cpp
    src/ui/tiles/GradientTile.cpp
    src/ui/tiles/GameTile.cpp
    src/ui/tiles/IconTile.cpp
    src/ui/tiles/MenuTile.cpp
    src/ui/tiles/RingTile.cpp
    src/ui/tiles/SaveIconTile.cpp
    src/ui/tiles/SavesMenuTile.cpp
    src/ui/tiles/TextTile.cpp
    src/ui/tiles/Tile.cpp
    src/ui/tiles/WidgetTile.cpp
    
    src/ui/widgets/ControllerWidget.cpp)

# CMAKE_CURRENT_SOURCE_DIR, not CMAKE_SOURCE_DIR: the latter points at the repo root (the emulator's src).
# Linking echo_core also puts the emulator's src on the include path, so emulator headers are included as "core/PlayStation.h" and so on.
target_include_directories(Echo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pl_mpeg)
target_link_libraries(Echo PRIVATE echo_core SDL3::SDL3 SDL3_ttf::SDL3_ttf SDL3_image::SDL3_image)

# Copy runtime assets and the emulator BIOS to the build directory next to the executable
file(COPY backgrounds boxart data fonts icons shaders DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
file(COPY ${CMAKE_SOURCE_DIR}/assets/SCPH1001.BIN DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/assets)
