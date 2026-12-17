cmake_minimum_required(VERSION 3.20)
project(orderbook LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(OB_SANITIZE "Build with ASan + UBSan" OFF)

if(OB_SANITIZE)
  if(MSVC)
    message(STATUS "OB_SANITIZE=ON with MSVC: enabling ASan (/fsanitize=address); UBSan/LSan are not supported on MSVC")
    add_compile_options(/fsanitize=address /Zi /Od)
    add_link_options(/INCREMENTAL:NO)
  else()
    add_compile_options(-fsanitize=address,undefined
                        -fno-omit-frame-pointer
                        -fno-sanitize-recover=undefined -g -O1)
    add_link_options(-fsanitize=address,undefined)
  endif()
  add_compile_definitions(OB_SANITIZED=1)
endif()

if(MSVC)
  add_compile_options(/W4 /WX)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror)
endif()

add_library(orderbook src/book.cpp)
target_include_directories(orderbook PUBLIC include)

add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE orderbook)

add_executable(fuzz_test tests/fuzz_test.cpp)
target_link_libraries(fuzz_test PRIVATE orderbook)
target_include_directories(fuzz_test PRIVATE ref)

add_executable(scenarios_test tests/scenarios_test.cpp)
target_link_libraries(scenarios_test PRIVATE orderbook)
target_include_directories(scenarios_test PRIVATE ref)

add_executable(ob_cli src/main.cpp)
target_link_libraries(ob_cli PRIVATE orderbook)

enable_testing()
add_test(NAME unit_tests COMMAND unit_tests)
add_test(NAME fuzz_test COMMAND fuzz_test)
add_test(NAME scenarios_test COMMAND scenarios_test)

foreach(N RANGE 1 14)
  add_test(NAME golden_s${N}
    COMMAND ${CMAKE_COMMAND}
      -DCLI=$<TARGET_FILE:ob_cli>
      -DIN=${CMAKE_SOURCE_DIR}/tests/golden/s${N}.csv
      -DEXPECTED=${CMAKE_SOURCE_DIR}/tests/golden/s${N}.expected
      -P ${CMAKE_SOURCE_DIR}/tests/run_golden.cmake)
endforeach()
