cmake_minimum_required(VERSION 3.5.1)
project(ckks_microbench CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(OpenFHE REQUIRED)
find_library(GMP_LIB gmp REQUIRED)
find_package(SEAL 4.1 QUIET)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${OpenFHE_CXX_FLAGS}")
include_directories(
  ${OPENMP_INCLUDES}
  ${OpenFHE_INCLUDE}
  ${OpenFHE_INCLUDE}/third-party/include
  ${OpenFHE_INCLUDE}/core
  ${OpenFHE_INCLUDE}/pke
  ${OpenFHE_INCLUDE}/binfhe
)
link_directories(${OpenFHE_LIBDIR} ${OPENMP_LIBRARIES})

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(ckks_microbench src/ckks_microbench.cpp)
add_executable(ckks_model_bench src/ckks_model_bench.cpp)
add_executable(mkckks_bench src/mkckks_bench.cpp)
add_executable(fl_net_round src/fl_net_round.cpp)
add_executable(ckks_error_check src/ckks_error_check.cpp)
add_executable(ckks_deserialize_check src/ckks_deserialize_check.cpp)
find_package(Threads REQUIRED)

# Paillier baseline depends only on GMP, not on OpenFHE.
add_executable(paillier_model_bench src/paillier_model_bench.cpp)
target_link_libraries(paillier_model_bench ${GMP_LIB})

# SEAL library-parity baseline; built only when Microsoft SEAL is available.
if(SEAL_FOUND)
  add_executable(seal_microbench src/seal_microbench.cpp)
  target_link_libraries(seal_microbench SEAL::seal)
else()
  message(STATUS "SEAL not found; skipping seal_microbench")
endif()

if(OpenFHE_SHARED)
  target_link_libraries(ckks_microbench ${OpenFHE_SHARED_LIBRARIES})
  target_link_libraries(ckks_model_bench ${OpenFHE_SHARED_LIBRARIES})
  target_link_libraries(mkckks_bench ${OpenFHE_SHARED_LIBRARIES})
  target_link_libraries(fl_net_round ${OpenFHE_SHARED_LIBRARIES} Threads::Threads)
  target_link_libraries(ckks_error_check ${OpenFHE_SHARED_LIBRARIES})
  target_link_libraries(ckks_deserialize_check ${OpenFHE_SHARED_LIBRARIES})
else()
  target_link_libraries(ckks_microbench ${OpenFHE_STATIC_LIBRARIES})
  target_link_libraries(ckks_model_bench ${OpenFHE_STATIC_LIBRARIES})
  target_link_libraries(mkckks_bench ${OpenFHE_STATIC_LIBRARIES})
  target_link_libraries(fl_net_round ${OpenFHE_STATIC_LIBRARIES} Threads::Threads)
  target_link_libraries(ckks_error_check ${OpenFHE_STATIC_LIBRARIES})
  target_link_libraries(ckks_deserialize_check ${OpenFHE_STATIC_LIBRARIES})
endif()
