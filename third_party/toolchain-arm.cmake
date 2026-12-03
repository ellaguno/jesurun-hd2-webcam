set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_C_COMPILER arm-linux-gnueabihf-gcc)
set(CMAKE_C_FLAGS "-O3 -mcpu=cortex-a8 -mfpu=neon -mfloat-abi=hard" CACHE STRING "")
