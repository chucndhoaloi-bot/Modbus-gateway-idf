cmake_minimum_required(VERSION 3.16)

# Modbus RTU/TCP/UDP Gateway
# Target board: WT32-ETH01 (ESP32 + LAN8720 RMII)
# Built from giáo trình Phase 0.0 → 1.1.

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(modbus_gateway)
