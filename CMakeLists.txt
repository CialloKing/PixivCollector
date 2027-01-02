cmake_minimum_required(VERSION 4.2)
project(PixivCollector VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
    add_compile_options(/utf-8 /permissive- /W4 /MP)
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Svg Concurrent Network)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(unofficial-webview2 CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
qt_standard_project_setup()
add_library(collector_core STATIC
    src/accounts/Accounts.cpp
    src/accounts/OAuth.cpp
    src/archive/Inspection.cpp
    src/archive/Backup.cpp
    src/archive/Personal.cpp
    src/archive/Relocate.cpp
    src/archive/Rebuild.cpp
    src/accounts/Profiles.cpp
    src/core/Settings.cpp
    src/core/Commands.cpp
    src/download/Archive.cpp
    src/download/Input.cpp
    src/filter/Rules.cpp
    src/providers/Pixiv.cpp
    src/providers/PixivApp.cpp
    src/providers/Booru.cpp
    src/scheduler/Engine.cpp
    src/scheduler/Bookmarks.cpp
    src/scheduler/ArtistBookmarks.cpp
    src/scheduler/Plans.cpp
    src/scheduler/Reviews.cpp
    src/scheduler/Refresh.cpp
    src/scheduler/Schedule.cpp
    src/scheduler/Tasks.cpp
    src/network/Transfer.cpp
    src/image/Tile.cpp
    src/image/Ugoira.cpp
    src/image/Convert.cpp
    src/image/Perceptual.cpp
    src/database/Database.cpp
    src/library/BatchDownloader.cpp
    src/library/Library.cpp
    src/library/Media.cpp
    src/library/Manifest.cpp
    src/library/Animation.cpp
    src/library/Availability.cpp
    src/library/Collection.cpp
    src/library/Content.cpp
    src/library/Copies.cpp
    src/library/Recycle.cpp
    src/library/FileChanges.cpp
    src/library/Scan.cpp
    src/library/Search.cpp
    src/library/Statistics.cpp
    src/library/Similarity.cpp
    src/library/Recognition.cpp)
target_include_directories(collector_core PUBLIC src)
target_link_libraries(collector_core PUBLIC Qt6::Gui Qt6::Network Qt6::Concurrent unofficial::sqlite3::sqlite3)
target_link_libraries(collector_core PRIVATE LibArchive::LibArchive)

add_library(collector_widgets STATIC
    apps/desktop/components/ControlStyle.cpp
    apps/desktop/components/Feedback.cpp
    apps/desktop/components/Layouts.cpp
    apps/desktop/components/Motion.cpp
    apps/desktop/components/Theme.cpp
    apps/desktop/components/Views.cpp
    apps/desktop/components/Widgets.cpp)
target_include_directories(collector_widgets PUBLIC apps/desktop)
target_link_libraries(collector_widgets PUBLIC Qt6::Widgets PRIVATE Qt6::Svg)
qt_add_resources(collector_widgets widget_resources
    PREFIX "/" BASE apps/desktop
    FILES apps/desktop/components/controls.qss)

add_library(collector_desktop STATIC
    apps/desktop/AccountDialog.cpp
    apps/desktop/Animations.cpp
    apps/desktop/ArchiveDialog.cpp
    apps/desktop/Inspections.cpp
    apps/desktop/Automation.cpp
    apps/desktop/Availability.cpp
    apps/desktop/Backups.cpp
    apps/desktop/Bookmarks.cpp
    apps/desktop/Browse.cpp
    apps/desktop/CompareView.cpp
    apps/desktop/DownloadForms.cpp
    apps/desktop/Downloads.cpp
    apps/desktop/Dashboard.cpp
    apps/desktop/Duplicates.cpp
    apps/desktop/GalleryView.cpp
    apps/desktop/Inspector.cpp
    apps/desktop/Keys.cpp
    apps/desktop/LoginView.cpp
    apps/desktop/OAuthBrowser.cpp
    apps/desktop/OAuthDialog.cpp
    apps/desktop/PixivClient.cpp
    apps/desktop/Reader.cpp
    apps/desktop/Review.cpp
    apps/desktop/Recovery.cpp
    apps/desktop/Similar.cpp
    apps/desktop/Tray.cpp
    apps/desktop/MainWindow.cpp
    apps/desktop/NewTask.cpp
    apps/desktop/PlanForms.cpp
    apps/desktop/Timing.cpp
    apps/desktop/Organize.cpp
    apps/desktop/PageCanvas.cpp
    apps/desktop/Preferences.cpp
    apps/desktop/Style.cpp)
target_include_directories(collector_desktop PUBLIC apps/desktop)
target_link_libraries(collector_desktop PUBLIC collector_core collector_widgets
    PRIVATE Qt6::Concurrent unofficial::webview2::webview2 shell32)
qt_add_resources(collector_desktop desktop_resources
    PREFIX "/" BASE resources
    FILES resources/themes/desktop.qss resources/icons/mark.svg resources/icons/empty.svg
        resources/scripts/pixiv-viewer.js resources/scripts/pixiv-bookmark.js)

# 发行程序只在这里链接一次内部静态库，测试和预览工具仍可独立选用各模块。
add_library(PixivCollectorRuntime SHARED
    apps/desktop/RunDesktop.cpp
    apps/cli/RunCli.cpp
    apps/cli/Mcp.cpp
    apps/cli/McpQueries.cpp)
target_include_directories(PixivCollectorRuntime PUBLIC apps)
target_compile_definitions(PixivCollectorRuntime PRIVATE APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(PixivCollectorRuntime PUBLIC Qt6::Core PRIVATE collector_desktop)
qt_add_resources(PixivCollectorRuntime mcp_catalog PREFIX "/" BASE apps/cli FILES apps/cli/tools.json)

qt_add_executable(PixivCollector WIN32 apps/desktop/Launcher.cpp)
add_executable(PixivCollectorCLI apps/cli/Launcher.cpp)
target_link_libraries(PixivCollector PRIVATE PixivCollectorRuntime)
target_link_libraries(PixivCollectorCLI PRIVATE PixivCollectorRuntime)

# vcpkg 根据导入表部署 DLL，Qt 运行时按名称加载的平台插件需单独复制。
function(deploy_plugin target plugin directory)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/${directory}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Qt6::${plugin}>"
                    "$<TARGET_FILE_DIR:${target}>/${directory}"
            VERBATIM)
    endif()
endfunction()

function(deploy_webview target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:unofficial::webview2::webview2>"
            "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
endfunction()

# 图像插件由 Qt 动态加载，主程序的导入表也不包含其编解码依赖。
if(WIN32)
    find_package(libjpeg-turbo CONFIG REQUIRED)
    find_package(WebP CONFIG REQUIRED)
    target_link_libraries(collector_core PRIVATE windowscodecs ole32 shell32 crypt32 WebP::webp WebP::libwebpmux)
endif()
function(deploy_images target)
    if(WIN32)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/imageformats"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:Qt6::QJpegPlugin>" "$<TARGET_FILE:Qt6::QGifPlugin>"
                "$<TARGET_FILE:Qt6::QWebpPlugin>" "$<TARGET_FILE_DIR:${target}>/imageformats"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:libjpeg-turbo::jpeg>" "$<TARGET_FILE:WebP::webp>"
                "$<TARGET_FILE:WebP::webpdemux>" "$<TARGET_FILE:WebP::libwebpmux>"
                "$<TARGET_FILE:WebP::sharpyuv>" "$<TARGET_FILE_DIR:${target}>"
            VERBATIM)
    endif()
endfunction()

deploy_plugin(PixivCollectorRuntime QWindowsIntegrationPlugin platforms)
deploy_plugin(PixivCollectorRuntime QSchannelBackendPlugin tls)
deploy_images(PixivCollectorRuntime)
deploy_webview(PixivCollectorRuntime)

# 仅供开发时预览。与主程序分开部署，避免把离屏插件打入发行包。
add_executable(WidgetGallery WIN32 EXCLUDE_FROM_ALL tools/WidgetGallery.cpp)
set_target_properties(WidgetGallery PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/gallery")
target_link_libraries(WidgetGallery PRIVATE collector_widgets)
qt_add_resources(WidgetGallery preview_icons
    PREFIX "/" BASE resources FILES resources/icons/mark.svg)
deploy_plugin(WidgetGallery QWindowsIntegrationPlugin platforms)
deploy_plugin(WidgetGallery QOffscreenIntegrationPlugin platforms)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
