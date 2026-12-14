cmake_minimum_required(VERSION 3.10)
project(LSMQueryDrivenCompaction)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

option(WITH_TESTS OFF)
option(WITH_TOOLS OFF)
option(WITH_ALL_TESTS OFF)
option(WITH_BENCHMARK_TOOLS OFF)
option(WITH_CORE_TOOLS OFF)
option(WITH_TRACE_TOOLS OFF)

add_subdirectory(lib/rocksdb)

# tectonic and load_gen are submodules; build only those that are checked out.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/lib/KV-WorkloadGenerator/CMakeLists.txt)
    add_subdirectory(lib/KV-WorkloadGenerator)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/lib/tectonic/Cargo.toml)
add_custom_target(tectonic-cli ALL
    COMMAND cargo build --release
    COMMAND ${CMAKE_COMMAND} -E copy
            ${CMAKE_CURRENT_SOURCE_DIR}/lib/tectonic/target/release/tectonic-cli
            ${CMAKE_CURRENT_SOURCE_DIR}/bin/tectonic-cli
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib/tectonic
    COMMENT "Building tectonic in release mode"
)
endif()

# Override to keep a second build from overwriting bin/working_version.
if(NOT RR_BIN_DIR)
  set(RR_BIN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/bin)
endif()

set(SOURCES
    src/aux_time.cc 
    src/buffer.cc
    src/db_env.cc
    src/event_listners.cc
    src/utils.cc
    src/run_workload.cc
    src/working_version.cc
    src/range_heat_tracker.cc
)

# Admission code is called from the iterator and DB code, so it is part of rocksdb.
set(RR_ADMISSION_SRCS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/admission_estimator.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/admission_policy.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/src/pressure_sampler.cc)
foreach(t rocksdb rocksdb-shared)
    target_sources(${t} PRIVATE ${RR_ADMISSION_SRCS})
    # PUBLIC: db_impl.h includes pressure_sampler.h, so dependents need it too.
    target_include_directories(${t} PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)
endforeach()

target_compile_definitions(rocksdb PRIVATE PRINT_TREE)
target_compile_definitions(rocksdb-shared PRIVATE PRINT_TREE)
set(RR_BIN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/bin CACHE PATH "working_version output dir")
# Per-query timing (range_queries.csv) and epoch stats, as in the Makefile.
option(RR_TIMER "Define TIMER and PROFILE for working_version" ON)
add_executable(working_version ${SOURCES})

target_include_directories(working_version PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/rocksdb/include
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/rocksdb  # rr_counters.h reads DBImpl counters
)
target_compile_definitions(working_version PRIVATE $<TARGET_PROPERTY:rocksdb,COMPILE_DEFINITIONS> ROCKSDB_USE_RTTI)

target_compile_options(working_version PRIVATE -O2)
if(RR_TIMER)
    target_compile_definitions(working_version PRIVATE TIMER PROFILE)
endif()

# Enables the per-query CSV instrumentation in src/run_workload.cc (C3);
# without it that code (and the ticker-based byte counts it depends on)
# never compiles in.
target_compile_definitions(working_version PRIVATE TIMER)

target_link_libraries(working_version PRIVATE
    rocksdb
    Threads::Threads
)

if(TARGET tectonic-cli)
    add_dependencies(working_version tectonic-cli)
endif()
set_target_properties(working_version PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${RR_BIN_DIR}
)
# Gate stress test: build with `make gate_test`.
add_executable(gate_test EXCLUDE_FROM_ALL tests/gate_test.cc src/db_env.cc
    src/buffer.cc src/utils.cc src/aux_time.cc src/event_listners.cc)
target_include_directories(gate_test PRIVATE include lib/rocksdb lib/rocksdb/include)
target_compile_definitions(gate_test PRIVATE $<TARGET_PROPERTY:rocksdb,COMPILE_DEFINITIONS> ROCKSDB_USE_RTTI)
target_link_libraries(gate_test PRIVATE rocksdb Threads::Threads)
set_target_properties(gate_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RR_BIN_DIR})
# Concurrent driver (B4): build with `make run_concurrent`.
add_executable(run_concurrent EXCLUDE_FROM_ALL src/run_concurrent.cc src/db_env.cc
    src/buffer.cc src/utils.cc src/aux_time.cc src/event_listners.cc)
target_include_directories(run_concurrent PRIVATE include lib/rocksdb lib/rocksdb/include)
target_compile_definitions(run_concurrent PRIVATE $<TARGET_PROPERTY:rocksdb,COMPILE_DEFINITIONS> ROCKSDB_USE_RTTI)
target_link_libraries(run_concurrent PRIVATE rocksdb Threads::Threads)
set_target_properties(run_concurrent PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RR_BIN_DIR})
# Pressure sampler smoke test (B8): build with `make pressure_sampler_test`.
add_executable(pressure_sampler_test EXCLUDE_FROM_ALL tests/pressure_sampler_test.cc)
target_include_directories(pressure_sampler_test PRIVATE src include lib/rocksdb lib/rocksdb/include)
target_compile_definitions(pressure_sampler_test PRIVATE $<TARGET_PROPERTY:rocksdb,COMPILE_DEFINITIONS> ROCKSDB_USE_RTTI)
target_link_libraries(pressure_sampler_test PRIVATE rocksdb Threads::Threads)
set_target_properties(pressure_sampler_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RR_BIN_DIR})
# Admission policy unit test: build with `make admission_test` (asserts kept on: -UNDEBUG).
add_executable(admission_test EXCLUDE_FROM_ALL tests/admission_test.cc)
target_include_directories(admission_test PRIVATE src include lib/rocksdb lib/rocksdb/include)
target_compile_definitions(admission_test PRIVATE $<TARGET_PROPERTY:rocksdb,COMPILE_DEFINITIONS> ROCKSDB_USE_RTTI)
target_compile_options(admission_test PRIVATE -UNDEBUG)
target_link_libraries(admission_test PRIVATE rocksdb Threads::Threads)
set_target_properties(admission_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RR_BIN_DIR})
# Crash-injection test (B9): configure a separate build with
# -DCMAKE_CXX_FLAGS=-DRR_CRASH_TEST so the kill hooks are compiled in, then `make crash_test`.
add_executable(crash_test EXCLUDE_FROM_ALL tests/crash_test.cc src/db_env.cc
    src/buffer.cc src/utils.cc src/aux_time.cc src/event_listners.cc)
target_include_directories(crash_test PRIVATE include tests lib/rocksdb lib/rocksdb/include)
target_compile_definitions(crash_test PRIVATE $<TARGET_PROPERTY:rocksdb,COMPILE_DEFINITIONS> ROCKSDB_USE_RTTI)
target_link_libraries(crash_test PRIVATE rocksdb Threads::Threads)
set_target_properties(crash_test PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${RR_BIN_DIR})
