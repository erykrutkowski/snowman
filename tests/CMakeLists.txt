add_executable(test-dataflow dataflow.cpp)
target_link_libraries(test-dataflow nc ${NC_QT_CORE})
add_test(NAME dataflow COMMAND test-dataflow)

add_executable(test-printer printer.cpp)
target_link_libraries(test-printer nc ${NC_QT_CORE})
add_test(NAME printer COMMAND test-printer)

add_executable(test-instructions instructions.cpp)
target_link_libraries(test-instructions nc ${NC_QT_CORE})
add_test(NAME instructions COMMAND test-instructions)

if(CMAKE_VERSION VERSION_LESS 3.12)
    find_package(PythonInterp 3.8 QUIET)
    set(Python3_EXECUTABLE "${PYTHON_EXECUTABLE}")
else()
    find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
endif()
if(Python3_EXECUTABLE)
    add_test(NAME images COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/images.py" $<TARGET_FILE:nocode>)
    set(raw_targets 8086 i386 x86-64 arm-le arm-be)
    if(NC_ENABLE_ARM64)
        list(APPEND raw_targets aarch64)
    endif()
    if(NC_ENABLE_MIPS)
        list(APPEND raw_targets mips-le mips-be)
    endif()
    add_test(NAME architectures COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/architectures.py"
        $<TARGET_FILE:nocode> ${raw_targets})
    if(NC_ENABLE_MIPS)
        add_test(NAME mips COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/mips.py" $<TARGET_FILE:nocode>)
    endif()
else()
    message(STATUS "Python 3.8 or newer is needed for the executable image tests")
endif()

if(Python3_EXECUTABLE AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING
        AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8
        AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_test(NAME corpus COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/corpus.py"
        $<TARGET_FILE:nocode> "${CMAKE_C_COMPILER}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/corpus"
        $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
endif()

set(NC_TEST_LLVM_DIR "" CACHE PATH "Directory with clang, ld.lld, ld64.lld and lld-link for optional image tests")
if(NC_TEST_LLVM_DIR AND Python3_EXECUTABLE)
    add_test(NAME targets COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/targets.py"
        $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/targets")
    if(NOT CMAKE_CROSSCOMPILING AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND UNIX
            AND "cxx_std_20" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
        add_test(NAME android-arm COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/android_arm.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/android-arm"
            $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        add_test(NAME android-imports COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/android_imports.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/android-imports")
        add_test(NAME arm-jni COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/arm_jni.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/arm-jni"
            $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        add_test(NAME arm-numeric COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/arm_numeric.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/arm-numeric"
            $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        add_test(NAME arm-calls COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/arm_calls.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/arm-calls"
            $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        add_test(NAME arm-structure COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/arm_structure.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/arm-structure"
            $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        # The recovered 32-bit code runs as a 32-bit program of the build host.
        include(CheckCXXSourceCompiles)
        set(CMAKE_REQUIRED_FLAGS -m32)
        set(CMAKE_REQUIRED_LIBRARIES -m32)
        check_cxx_source_compiles("#include <cstdio>\nint main() { return std::puts(\"\") < 0; }" NC_TEST_HOST32)
        unset(CMAKE_REQUIRED_FLAGS)
        unset(CMAKE_REQUIRED_LIBRARIES)
        include(ProcessorCount)
        ProcessorCount(processors)
        if(NC_TEST_HOST32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i[3-6]86")
            # The first seeds are arbitrary, the others found mistakes.
            add_test(NAME arm-random COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/random_programs.py"
                $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/arm-random"
                --target=arm,thumb --seeds=3000-3005,3009,3013,3016,3027,3069,3079,3084,3086,3098,3403,3411,3500,3506
                $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
            # It starts one thread per processor.
            set_tests_properties(arm-random PROPERTIES PROCESSORS "${processors}")
        endif()
        # The checksums from QEMU are a part of the fixtures. With QEMU itself
        # the test also proves that they are still right.
        find_program(NC_TEST_QEMU_ARM qemu-arm)
        find_program(NC_TEST_QEMU_AARCH64 qemu-aarch64)
        set(qemu_option)
        if(NC_TEST_QEMU_ARM AND NC_TEST_QEMU_AARCH64)
            get_filename_component(qemu_dir "${NC_TEST_QEMU_ARM}" DIRECTORY)
            set(qemu_option "--qemu=${qemu_dir}")
        endif()
        add_test(NAME arm-semantics COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/semantics.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/arm-semantics"
            ${qemu_option} $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
    endif()
endif()

option(NC_TEST_HISTORY "Read historical examples from a full Git checkout" OFF)
if(NC_TEST_HISTORY AND Python3_EXECUTABLE)
    add_test(NAME historical COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/historical.py"
        $<TARGET_FILE:nocode>)
endif()

if(NC_ENABLE_ARM64 AND Python3_EXECUTABLE)
    add_test(NAME arm64 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/arm64.py" $<TARGET_FILE:nocode>)
    if(NC_TEST_LLVM_DIR AND NOT CMAKE_CROSSCOMPILING AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND UNIX)
        add_test(NAME arm64-corpus COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/arm64_corpus.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/arm64"
            $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        # The first seeds are arbitrary, the others found mistakes.
        add_test(NAME arm64-random COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/random_programs.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/random"
            --seeds=20-29,38,50,172,267,319,602,642,692,706,848,863,962,1029,1403,1405,1443 $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        add_test(NAME arm64-random-numbers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/random_programs.py"
            $<TARGET_FILE:nocode> "${NC_TEST_LLVM_DIR}" "${CMAKE_CXX_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/random-numbers"
            --seeds=0-3,7,12,14,16,267,358 --numbers $<$<BOOL:${ENABLE_SANITIZER}>:--ubsan>)
        # These tests start one thread per processor.
        set_tests_properties(arm64-random arm64-random-numbers PROPERTIES PROCESSORS "${processors}")
    endif()
endif()

if(NC_BUILD_GUI AND NC_QT5 AND Python3_EXECUTABLE AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
        AND NOT CMAKE_CROSSCOMPILING)
    add_executable(test-gui gui.cpp)
    target_link_libraries(test-gui nc-gui)
    add_test(NAME gui COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gui.py"
        $<TARGET_FILE:nocode> $<TARGET_FILE:snowman> $<TARGET_FILE:test-gui>)
    set_tests_properties(gui PROPERTIES TIMEOUT 75)
endif()
