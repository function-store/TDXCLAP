cmake_minimum_required(VERSION 3.22)
project(TDXCLAP CXX)

# A CLAP host as a TouchDesigner custom CHOP (docs/design.md).
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Derivative's headers stay in the TouchDesigner install. 2025.33070 is the oldest here with saveData()/loadData().
set(TD_DIR "C:/Program Files/Derivative/TouchDesigner.2025.33070" CACHE PATH "TouchDesigner to build against")
set(CLAP_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/third_party/clap/include") # CLAP 1.2.10, commit 195b42a

if(NOT EXISTS "${TD_DIR}/Samples/CPlusPlus/CHOPWithPythonClass/CHOP_CPlusPlusBase.h")
    message(FATAL_ERROR "No TouchDesigner headers under ${TD_DIR}: set TD_DIR to an installed 2025 build")
endif()

add_library(ClapHost STATIC src/ClapHost.cpp src/ClapHost.h src/Inputs.cpp src/Inputs.h src/Playhead.cpp src/Playhead.h src/PluginWindow.cpp src/PluginWindow.h)
target_include_directories(ClapHost PUBLIC src "${CLAP_INCLUDE}")
target_compile_options(ClapHost PRIVATE /W4)
target_compile_definitions(ClapHost PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)

add_library(ClapCHOP MODULE src/ClapCHOP.cpp)
target_include_directories(ClapCHOP PRIVATE
    "${TD_DIR}/Samples/CPlusPlus/CHOPWithPythonClass"
    "${TD_DIR}/Samples/CPlusPlus/3rdParty/Python/Include"
    "${TD_DIR}/Samples/CPlusPlus/3rdParty/Python/Include/PC")
target_link_directories(ClapCHOP PRIVATE "${TD_DIR}/Samples/CPlusPlus/3rdParty/Python/lib/x64")
target_link_libraries(ClapCHOP PRIVATE ClapHost)

# The example instrument. One file, which needs nothing but CLAP's headers
add_library(Swarm MODULE example/Swarm.cpp)
target_include_directories(Swarm PRIVATE "${CLAP_INCLUDE}")
target_compile_options(Swarm PRIVATE /W4)
target_compile_definitions(Swarm PRIVATE UNICODE _UNICODE)
set_target_properties(Swarm PROPERTIES SUFFIX ".clap")

# What demo/SwarmDemo.toe loads. Not part of a normal build: the operator cannot be replaced while the demo is open
add_custom_target(demo
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_LIST_DIR}/demo/Plugins"
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:ClapCHOP> $<TARGET_FILE:Swarm> "${CMAKE_CURRENT_LIST_DIR}/demo/Plugins"
    DEPENDS ClapCHOP Swarm)

add_executable(ClapHostCheck test/HostCheck.cpp)
target_link_libraries(ClapHostCheck PRIVATE ClapHost)
target_compile_definitions(ClapHostCheck PRIVATE NOMINMAX)
