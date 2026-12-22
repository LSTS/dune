option(DUNE_USE_BOOST "Enable Boost support" ON)

if (NOT DUNE_USE_BOOST)
  return()
endif()

message(STATUS "Looking for Boost library")
find_package(Boost 1.80 QUIET)

if(Boost_FOUND)
  message(STATUS "Looking for Boost library - Success")
  include_directories(${Boost_INCLUDE_DIRS})
  add_definitions(-DDUNE_SYS_HAS_BOOST)
else()
  message(STATUS "Looking for Boost library - Failed")
endif()