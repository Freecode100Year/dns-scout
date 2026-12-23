cmake_minimum_required(VERSION 3.21)
# The helper has to be root's own, so the app installs system-wide only.
set(CMAKE_INSTALL_PREFIX /usr CACHE PATH "Install prefix")
project(dns-scout VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB dns-scout_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM dns-scout_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(dns-scout_core STATIC ${dns-scout_sources})
target_include_directories(dns-scout_core PUBLIC src)
target_link_libraries(dns-scout_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_options(dns-scout_core PUBLIC -Wall -Wextra)

include(GNUInstallDirs)
# The app only ever asks for root on this installed, root-owned copy, at the
# path the polkit policy names.
target_compile_definitions(dns-scout_core PRIVATE HELPER_PATH="/usr/lib/dns-scout/dns-scout-apply")

add_executable(dns-scout src/main.cpp src/resources.qrc)
target_compile_definitions(dns-scout PRIVATE APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(dns-scout PRIVATE dns-scout_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(dns-scout_tests tests/dns-scout_tests.cpp src/resources.qrc)
target_link_libraries(dns-scout_tests PRIVATE dns-scout_core Qt6::Test)
target_compile_definitions(dns-scout_tests PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# Every test function is a test of its own, so they run side by side. The list
# comes from the source: a new function is picked up, never left out.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS tests/dns-scout_tests.cpp)
file(STRINGS tests/dns-scout_tests.cpp test_lines REGEX "^    void [A-Za-z0-9]+\\(\\) {$")
list(REMOVE_ITEM test_lines "    void serve() {")
foreach(line IN LISTS test_lines)
  string(REGEX REPLACE "^    void ([A-Za-z0-9]+).*" "\\1" function "${line}")
  add_test(NAME ${function} COMMAND dns-scout_tests ${function})
  set_tests_properties(${function} PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
endforeach()

install(TARGETS dns-scout RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS share/dns-scout-apply DESTINATION lib/dns-scout)
install(FILES share/org.freecode100year.dns-scout.policy DESTINATION ${CMAKE_INSTALL_DATADIR}/polkit-1/actions)
install(FILES share/dns-scout.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/dns-scout.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/dns-scout)
