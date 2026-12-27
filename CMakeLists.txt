cmake_minimum_required(VERSION 3.20)
project(kv_journal VERSION 0.2.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

add_library(kv_journal STATIC src/conversation_file.cpp src/kv_journal.cpp)
target_include_directories(kv_journal PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
# Implementation headers are private: they live in src/internal/, are used through a
# CMake file set (visible to this target and its tests in the build tree) and are
# never installed, so the package ships exactly one header: kv_journal/kv_journal.hpp.
target_sources(kv_journal PRIVATE FILE_SET kv_journal_internal_headers TYPE HEADERS
  BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/src
  FILES ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_buffer.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_cache.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_disk.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_disk_async.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_disk_index.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_file.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_memory.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/conversation_segment_pool.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/geometries/flash_next.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/geometry.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/geometry_checks.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/progress.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/core/session_save_reclaim.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/artifact/model_family.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/internal/kernels/qsa.hpp)
target_compile_features(kv_journal PUBLIC cxx_std_20)

if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(kv_journal PUBLIC Threads::Threads)
  enable_testing()

  set(KV_JOURNAL_TESTS
    kv_journal_api_test
    kv_journal_disk_test
    kv_journal_consumer_test
    kv_journal_chain_test
    kv_journal_chain_api_test
    kv_journal_namespace_test
    kv_journal_keep_test
    kv_journal_recovery_test
    kv_journal_fault_test
    conversation_file_test
    conversation_journal_test
    conversation_disk_test
    conversation_disk_async_test
    conversation_persistent_test
    conversation_tiers_test
    session_save_reclaim_test
    kv_journal_contracts_test
    kv_journal_prefix_test
  )

  foreach(test_name IN LISTS KV_JOURNAL_TESTS)
    add_executable(${test_name} src/${test_name}.cpp)
    target_include_directories(${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(${test_name} PRIVATE kv_journal)
    add_test(NAME ${test_name} COMMAND ${test_name})
  endforeach()

  add_executable(kv_journal_roundtrip examples/roundtrip.cpp)
  target_include_directories(kv_journal_roundtrip PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(kv_journal_roundtrip PRIVATE kv_journal)

  add_executable(kv_journal_chain_cost tools/chain_cost.cpp)
  target_include_directories(kv_journal_chain_cost PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(kv_journal_chain_cost PRIVATE kv_journal)

  add_executable(kv_journal_store_big_cost tools/store_big_cost.cpp)
  target_include_directories(kv_journal_store_big_cost PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(kv_journal_store_big_cost PRIVATE kv_journal)

  # Standing observations of the prefix-reuse policy (docs/PREFIX-REUSE.md). Not tests:
  # they print what the matcher and the boundary-selection policy do.
  add_executable(kv_journal_prefix_probe tools/prefix_probe.cpp)
  target_link_libraries(kv_journal_prefix_probe PRIVATE kv_journal)

  add_executable(kv_journal_pin_policy_probe tools/pin_policy_probe.cpp)
  target_include_directories(kv_journal_pin_policy_probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(kv_journal_pin_policy_probe PRIVATE kv_journal)
endif()

# Install/package: headers, static library, licenses and CMake package files.
install(TARGETS kv_journal EXPORT kv_journalTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES LICENSE-MIT-0 NOTICE.md LICENSES/Strata-MIT.txt
  DESTINATION ${CMAKE_INSTALL_DATADIR}/kv_journal)

include(CMakePackageConfigHelpers)
configure_package_config_file(
  cmake/kv_journalConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/kv_journalConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kv_journal)
write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/kv_journalConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion)
install(EXPORT kv_journalTargets
  FILE kv_journalTargets.cmake
  NAMESPACE kv_journal::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kv_journal)
install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/kv_journalConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/kv_journalConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kv_journal)
