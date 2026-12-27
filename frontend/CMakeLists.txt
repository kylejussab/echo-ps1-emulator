# Echo: Dashboard and emulator combined in a single SDL3 app.
# Included via add_subdirectory(frontend) from the repo root.
# Standard, build type, and CMAKE_PREFIX_PATH are inherited from the root.

find_package(SDL3 REQUIRED CONFIG)

find_package(CURL REQUIRED)

find_package(Threads REQUIRED)

# Reads controls.db
include(FetchContent)
FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(json)

set(RCHEEVOS_DIR ${CMAKE_SOURCE_DIR}/thirdParty/rcheevos)

file(GLOB_RECURSE RCHEEVOS_SOURCES CONFIGURE_DEPENDS ${RCHEEVOS_DIR}/src/*.c )

list(FILTER RCHEEVOS_SOURCES EXCLUDE REGEX "rc_libretro|raintegration")

add_library(rcheevos STATIC ${RCHEEVOS_SOURCES})
target_include_directories(rcheevos PUBLIC ${RCHEEVOS_DIR}/include)
target_compile_definitions(rcheevos PUBLIC RC_CLIENT_SUPPORTS_HASH=1 RC_DISABLE_LUA=1)

add_executable(Echo
    src/main.cpp

    src/achievements/Achievements.cpp
    src/achievements/AchievementsHttp.cpp
    src/achievements/GameTrophies.cpp
    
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
    src/app/QrCode.cpp
    src/app/SaveStore.cpp
    src/app/SettingsMenu.cpp
    src/app/SdlRuntime.cpp
    src/app/SignInServer.cpp
    src/app/UserData.cpp

    src/gfx/GameView.cpp
    src/gfx/GPUTexture.cpp
    src/gfx/PicturePreview.cpp
    src/gfx/Renderer.cpp

    src/input/ControllerInput.cpp
    src/input/GuideButton.cpp

    src/library/ControlsDatabase.cpp
    src/library/DiscReader.cpp
    src/library/GameDatabase.cpp
    src/library/GameLibrary.cpp
    src/library/GameScanner.cpp

    src/ui/components/AchievementsHud.cpp
    src/ui/components/AmbientBackground.cpp
    src/ui/components/ControlCenter.cpp
    src/ui/components/GameBackground.cpp
    src/ui/components/FrameRateHud.cpp
    src/ui/components/NavBar.cpp
    src/ui/components/NotificationCenter.cpp
    src/ui/components/ScreenFade.cpp
    src/ui/components/TabFader.cpp

    src/ui/layouts/CollectionGrid.cpp
    src/ui/layouts/RecentlyPlayedRow.cpp
    src/ui/layouts/WidgetRow.cpp
    
    src/ui/screens/CrashScreen.cpp
    src/ui/screens/EmptyState.cpp
    src/ui/screens/GameTrophyScreen.cpp
    src/ui/screens/PictureScreen.cpp
    src/ui/screens/SignInScreen.cpp
    src/ui/screens/TrophyScreen.cpp
    
    src/ui/tiles/BadgeTile.cpp
    src/ui/tiles/CircleIconTile.cpp
    src/ui/tiles/ControlsTile.cpp
    src/ui/tiles/GradientTile.cpp
    src/ui/tiles/GameInfoMenuTile.cpp
    src/ui/tiles/GameTile.cpp
    src/ui/tiles/GeneratedArt.cpp
    src/ui/tiles/IconTile.cpp
    src/ui/tiles/ImageTile.cpp
    src/ui/tiles/MenuTile.cpp
    src/ui/tiles/RingTile.cpp
    src/ui/tiles/SaveIconTile.cpp
    src/ui/tiles/SavesMenuTile.cpp
    src/ui/tiles/SettingsTile.cpp
    src/ui/tiles/TextTile.cpp
    src/ui/tiles/Tile.cpp
    src/ui/tiles/WidgetTile.cpp
    
    src/ui/widgets/ControllerWidget.cpp
    src/ui/widgets/TrophyWidget.cpp)

# CMAKE_CURRENT_SOURCE_DIR, not CMAKE_SOURCE_DIR: the latter is the repo root, not frontend/.
# Linking echo_core also puts emulator/ on the include path, so emulator headers are included as "core/PlayStation.h" and so on.
target_include_directories(Echo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/thirdParty/pl_mpeg)
target_link_libraries(Echo PRIVATE echo_core SDL3::SDL3 SDL3_ttf::SDL3_ttf SDL3_image::SDL3_image rcheevos CURL::libcurl)

target_link_libraries(Echo PRIVATE Threads::Threads nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(Echo PRIVATE ws2_32)
endif()

# Copy runtime assets to the build directory next to the executable
file(COPY data fonts icons shaders web DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
