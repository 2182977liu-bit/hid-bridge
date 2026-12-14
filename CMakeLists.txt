# 顶层工程文件：声明工程名并引入 ESP-IDF 的构建脚本
cmake_minimum_required(VERSION 3.16)

# 工程名，会出现在固件和构建目录里
set(PROJECT_VER "0.1.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hid_bridge)
