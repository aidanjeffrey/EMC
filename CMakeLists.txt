# file-format: 1.0.0
cmake_minimum_required(VERSION 3.20)

set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)
set(CMAKE_C_COMPILER_FORCED TRUE)
set(CMAKE_CXX_COMPILER_FORCED TRUE)

include(cmake/target.cmake)
include(cmake/${TOOLCHAIN_FILE})

project(EMC_V0)
add_executable(EMC_V0)
include(cmake/files.cmake)
include(cmake/flags.cmake)
include(cmake/components.cmake)

set(PLC_USE_RS485_DRIVER_ENABLE "0" CACHE STRING "Enable USART2 hardware RS485 driver-enable on PA1")
set(PLC_FIRMWARE_ROLE_DI_CARD "0" CACHE STRING "Build firmware as an 8-channel DI card responder")
set(PLC_CARD_ADDRESS "1" CACHE STRING "PLC IO card address")

# Stubs to be able to add compiler flag overrides, e.g. -Os
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
  # Add additional source files here
  app.c
  plc_rs485.c
  usb_cdc.c
)

target_include_directories(${CMAKE_PROJECT_NAME} PUBLIC
  # Add additional include directories here
)

target_compile_definitions(${CMAKE_PROJECT_NAME} PUBLIC
  # Add additional defined symbols here
  PLC_USE_RS485_DRIVER_ENABLE=${PLC_USE_RS485_DRIVER_ENABLE}
  PLC_FIRMWARE_ROLE_DI_CARD=${PLC_FIRMWARE_ROLE_DI_CARD}
  PLC_CARD_ADDRESS=${PLC_CARD_ADDRESS}
)

target_compile_options(${CMAKE_PROJECT_NAME} PUBLIC
  # Add additional compiler flags here
)

target_link_options(${CMAKE_PROJECT_NAME} PUBLIC
  # Add additional linker flags here
)

target_link_directories(${CMAKE_PROJECT_NAME} PUBLIC
  # Add additional linker search directories here
)

target_link_libraries(${CMAKE_PROJECT_NAME} PUBLIC
  # Add additional linker libraries here
)
