# Component CMakeLists.txt (inside src/). Selects exactly one benchmark source.
# Variables come from platformio.ini: board_build.cmake_extra_args = -DBENCH_APP=n [-DBENCH_DEFS=...]
#   BENCH_APP 1 = FreeRTOS, 2 = bare-metal style
#   BENCH_DEFS = optional extra macro, e.g. ENABLE_LOAD, ENABLE_ISR_LOAD, ENABLE_MASKED
if(NOT DEFINED BENCH_APP)
  set(BENCH_APP 2)
endif()

if(BENCH_APP EQUAL 1)
  set(app_sources freertos_benchmark.c)
elseif(BENCH_APP EQUAL 2)
  set(app_sources bare_metal_benchmark.c)
else()
  message(FATAL_ERROR "BENCH_APP must be 1 (FreeRTOS) or 2 (bare-metal) for ESP-IDF builds")
endif()

message(STATUS "BENCHMARK: BENCH_APP=${BENCH_APP} BENCH_DEFS='${BENCH_DEFS}' source=${app_sources}")

idf_component_register(SRCS ${app_sources}
                       INCLUDE_DIRS ".")

target_compile_definitions(${COMPONENT_LIB} PRIVATE BENCH_APP=${BENCH_APP} BENCH_CORE=1)
if(BENCH_DEFS)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE ${BENCH_DEFS})
endif()
