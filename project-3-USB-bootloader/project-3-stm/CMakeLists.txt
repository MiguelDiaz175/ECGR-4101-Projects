cmake_minimum_required(VERSION 3.22)

# This file is generated once by STM32CubeMX and may be customized.

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

set(CMAKE_PROJECT_NAME Project3_USB_Bootloader)
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

enable_language(C ASM)

add_executable(${CMAKE_PROJECT_NAME})

add_subdirectory(cmake/stm32cubemx)

target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user-defined library search paths here.
)

target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add application source files here. CubeMX sources are added below.
)

target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add application include paths here.
)

target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add application compile definitions here.
)

list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx
)
