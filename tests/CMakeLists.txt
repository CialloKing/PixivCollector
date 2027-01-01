find_package(Qt6 REQUIRED COMPONENTS Test)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
qt_add_executable(settings_test settings_test.cpp)
target_link_libraries(settings_test PRIVATE collector_core Qt6::Test)
add_test(NAME settings COMMAND settings_test -o -,txt)

qt_add_executable(library_test library_test.cpp)
target_link_libraries(library_test PRIVATE collector_core Qt6::Test)
deploy_images(library_test)
add_test(NAME library COMMAND library_test -o -,txt)

qt_add_executable(download_test download_test.cpp)
target_link_libraries(download_test PRIVATE collector_core Qt6::Test)
deploy_images(download_test)
add_test(NAME download COMMAND download_test -o -,txt)

qt_add_executable(media_test media_test.cpp)
target_link_libraries(media_test PRIVATE collector_core LibArchive::LibArchive Qt6::Test)
deploy_images(media_test)
add_test(NAME media COMMAND media_test -o -,txt)

# 只在测试中使用与当前 Qt 配套的离屏插件控制接口，避免改动真实显示器。
find_package(Qt6GuiPrivate CONFIG REQUIRED)
qt_add_executable(desktop_test desktop_test.cpp)
target_link_libraries(desktop_test PRIVATE collector_desktop Qt6::Test Qt6::GuiPrivate)
deploy_plugin(desktop_test QOffscreenIntegrationPlugin platforms)
deploy_images(desktop_test)
deploy_webview(desktop_test)
add_test(NAME desktop COMMAND desktop_test -platform offscreen -o -,txt)
set_tests_properties(desktop PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_SCALE_FACTOR=1")

# 只在开发机已有 Node.js 时运行网页解析测试，桌面程序仍由 WebView2 执行脚本。
find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
    add_test(NAME pixiv_viewer COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/pixiv_viewer_test.js")
    add_test(NAME mcp COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/mcp_test.js" "$<TARGET_FILE:PixivCollectorCLI>")
endif()

# 只在明确指定目标时构建，性能测量使用独立的可丢弃图库。
add_executable(gallery_benchmark EXCLUDE_FROM_ALL ../tools/benchmark.cpp)
target_link_libraries(gallery_benchmark PRIVATE collector_desktop Qt6::Test psapi)
deploy_plugin(gallery_benchmark QOffscreenIntegrationPlugin platforms)
deploy_webview(gallery_benchmark)
deploy_images(gallery_benchmark)
