# SPDX-License-Identifier: MIT-0
# Consumer project used by tools/external-check.sh: it is generated OUTSIDE the source tree of the
# library and consumes it only through find_package + the imported target, like any third-party user.
cmake_minimum_required(VERSION 3.20)
project(kv_journal_external_check CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(kv_journal CONFIG REQUIRED)

add_executable(external_check consumer.cpp)
target_link_libraries(external_check PRIVATE kv_journal::kv_journal)
