find_package(Qt6 REQUIRED COMPONENTS Test)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
qt_add_executable(settings_test settings_test.cpp)
target_link_libraries(settings_test PRIVATE collector_core Qt6::Test)
add_test(NAME settings COMMAND settings_test -o -,txt)

qt_add_executable(library_test library_test.cpp)
target_link_libraries(library_test PRIVATE collector_core Qt6::Test)
deploy_images(library_test)
add_test(NAME library COMMAND library_test -o -,txt)

# 只在测试中使用与当前 Qt 配套的离屏插件控制接口，避免改动真实显示器。
find_package(Qt6GuiPrivate CONFIG REQUIRED)
qt_add_executable(desktop_test desktop_test.cpp)
target_link_libraries(desktop_test PRIVATE collector_desktop Qt6::Test Qt6::GuiPrivate)
deploy_platform(desktop_test QOffscreenIntegrationPlugin)
deploy_images(desktop_test)
add_test(NAME desktop COMMAND desktop_test -platform offscreen -o -,txt)
set_tests_properties(desktop PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_SCALE_FACTOR=1")
