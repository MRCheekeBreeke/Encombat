cmake_minimum_required(VERSION 3.16)
project(Encombat LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-unused-function)

# ---------------------------------------------------------------- vendored libs
file(GLOB LUA_SOURCES "${CMAKE_SOURCE_DIR}/third_party/lua/*.c")
list(REMOVE_ITEM LUA_SOURCES
  "${CMAKE_SOURCE_DIR}/third_party/lua/lua.c"
  "${CMAKE_SOURCE_DIR}/third_party/lua/print.c"
  "${CMAKE_SOURCE_DIR}/third_party/lua/luac.c"
  "${CMAKE_SOURCE_DIR}/third_party/lua/luaconf.h")

add_library(third_party STATIC
  "${CMAKE_SOURCE_DIR}/third_party/lua/onelua.c"
  "${CMAKE_SOURCE_DIR}/third_party/miniz.c"
  "${CMAKE_SOURCE_DIR}/third_party/miniz_tdef.c"
  "${CMAKE_SOURCE_DIR}/third_party/miniz_tinfl.c"
  "${CMAKE_SOURCE_DIR}/third_party/gl_stub.cpp"
  "${CMAKE_SOURCE_DIR}/third_party/gl_api.cpp")
target_include_directories(third_party PUBLIC
  "${CMAKE_SOURCE_DIR}/third_party"
  "${CMAKE_SOURCE_DIR}/third_party/lua")
if(NOT WIN32)
  target_include_directories(third_party PUBLIC "${CMAKE_SOURCE_DIR}/third_party/gl_headless")
endif()
target_compile_definitions(third_party PUBLIC LUA_USE_POSIX PRIVATE LUA_LIB)
find_package(Threads REQUIRED)
target_link_libraries(third_party PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

# ---------------------------------------------------------------- engine core
set(CORE_SOURCES
  src/main.cpp
  src/core/globals.cpp
  src/core/log.cpp
  src/core/config.cpp
  src/core/console.cpp
  src/core/script.cpp
  src/core/input.cpp
  src/core/window.cpp
  src/core/renderer.cpp
  src/core/text.cpp
  src/core/texture.cpp
  src/core/model.cpp
  src/core/particles.cpp
  src/core/audio.cpp
  src/core/lights.cpp
	src/core/collision.cpp
	src/core/dsp.cpp
	src/core/physics.cpp
  src/core/ballistics.cpp
  src/core/world.cpp
  src/core/player.cpp
  src/core/weapons.cpp
  src/core/hud.cpp
  src/core/menus.cpp
  src/core/net.cpp
  src/core/game.cpp
  src/core/commands.cpp)

add_library(encombat_core STATIC ${CORE_SOURCES})
target_include_directories(encombat_core PUBLIC
  "${CMAKE_SOURCE_DIR}/src"
  "${CMAKE_SOURCE_DIR}/third_party")
target_link_libraries(encombat_core PUBLIC third_party)

# ---------------------------------------------------------------- targets
add_executable(encombat WIN32 src/app_main.cpp)
target_link_libraries(encombat PRIVATE encombat_core)

add_executable(encombat_server src/server_main.cpp)
target_link_libraries(encombat_server PRIVATE encombat_core)

add_executable(encombat_tests src/tests.cpp)
target_link_libraries(encombat_tests PRIVATE encombat_core)

# ---------------------------------------------------------------- assets
add_custom_target(assets
  COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/make_assets.py" --out "${CMAKE_SOURCE_DIR}/data"
  COMMENT "Generating Encombat assets into data/")

add_custom_target(run
  DEPENDS encombat assets
  COMMAND "${CMAKE_BINARY_DIR}/encombat" --data "${CMAKE_SOURCE_DIR}/data"
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
  COMMENT "Running Encombat")

add_custom_target(run_server
  DEPENDS encombat_server assets
  COMMAND "${CMAKE_BINARY_DIR}/encombat_server" --data "${CMAKE_SOURCE_DIR}/data"
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
  COMMENT "Running dedicated server")

add_custom_target(test
  DEPENDS encombat_tests assets
  COMMAND "${CMAKE_BINARY_DIR}/encombat_tests" --data "${CMAKE_SOURCE_DIR}/data"
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
  COMMENT "Running Encombat tests")
