cmake_minimum_required(VERSION 3.20)
project(5reep4thy-com-backend LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Homebrew keeps these out of the default search path.
if(APPLE)
  list(APPEND CMAKE_PREFIX_PATH /opt/homebrew/opt/openssl@3 /opt/homebrew/opt/sqlite)
endif()

find_package(Threads REQUIRED)
find_package(OpenSSL 3.0 REQUIRED)
find_package(SQLite3 REQUIRED)
# CMake 4 renamed this target.
if(TARGET SQLite3::SQLite3)
  set(SQLITE_TARGET SQLite3::SQLite3)
else()
  set(SQLITE_TARGET SQLite::SQLite3)
endif()

# Only Boost headers are needed (Asio, Beast, JSON). Looks in -DBOOST_ROOT=...,
# then a sibling ../boost checkout, then the system include directories.
find_path(BOOST_HEADERS boost/beast.hpp
  HINTS ${BOOST_ROOT} ${BOOST_ROOT}/include ${CMAKE_SOURCE_DIR}/../boost)
if(NOT BOOST_HEADERS)
  message(FATAL_ERROR "Boost headers not found. Install libboost-dev or pass -DBOOST_ROOT=/path/to/boost")
endif()

# A Boost source checkout updated without re-running `b2 headers` can have stale links
# for headers that moved between libraries, so also search those libraries directly.
foreach(lib config core)
  if(EXISTS ${BOOST_HEADERS}/libs/${lib}/include)
    list(APPEND BOOST_EXTRA_HEADERS ${BOOST_HEADERS}/libs/${lib}/include)
  endif()
endforeach()

add_executable(${PROJECT_NAME}
  src/main.cpp
  src/server.cpp
  src/static_files.cpp
  src/accounts.cpp
  src/accounts_api.cpp
  src/admin_api.cpp
  src/google.cpp
  src/files_api.cpp
  src/releases.cpp
  src/sending.cpp
  src/photos_api.cpp
  src/moon.cpp
  src/chat.cpp
  src/switch.cpp
  src/api.cpp
  src/store.cpp
  src/crypto.cpp
  src/boost_json.cpp)
target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE ${BOOST_HEADERS} ${BOOST_EXTRA_HEADERS})
target_include_directories(${PROJECT_NAME} PRIVATE game/shared)
target_link_libraries(${PROJECT_NAME} PRIVATE OpenSSL::SSL OpenSSL::Crypto ${SQLITE_TARGET} Threads::Threads)
# How much of a download is read from disk at a time; the default is 4096.
target_compile_definitions(${PROJECT_NAME} PRIVATE BOOST_BEAST_FILE_BUFFER_SIZE=65536)
target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -fstack-protector-strong)

# Watches the machine's log and emails the owner; see deploy/alerts-setup.sh.
add_executable(5reep4thy-com-alerts src/alerts.cpp src/boost_json.cpp)
target_include_directories(5reep4thy-com-alerts SYSTEM PRIVATE ${BOOST_HEADERS} ${BOOST_EXTRA_HEADERS})
target_compile_options(5reep4thy-com-alerts PRIVATE -Wall -Wextra -fstack-protector-strong)
