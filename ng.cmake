# OpenPapyrusProfiler.dll on alandtse's CommonLibSSE-NG; included by E:/WorkSpace/ng-build/CMakeLists.txt (see ng_plugin there)
find_package(minhook CONFIG REQUIRED)
ng_plugin(TARGET OpenPapyrusProfiler NAME OpenPapyrusProfiler VERSION 1.0.1 AUTHOR "CageTV" ROOT "${CMAKE_CURRENT_LIST_DIR}"
    SOURCES src/main.cpp src/Symbols.cpp src/Profiler.cpp src/Live.cpp src/UI.cpp
    INCLUDES "${CMAKE_CURRENT_LIST_DIR}/src" "${CMAKE_CURRENT_LIST_DIR}/include"
    PCH "${CMAKE_CURRENT_LIST_DIR}/src/PCH.h"
    LIBS dbghelp minhook::minhook nlohmann_json::nlohmann_json)
