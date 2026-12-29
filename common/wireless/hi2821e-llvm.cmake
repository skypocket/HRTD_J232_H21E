set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv32)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(HISPARK_TOOLS "C:/Program Files/HiSpark Studio/tools/Windows" CACHE PATH "HiSpark Studio tool directory")
set(_llvm "${HISPARK_TOOLS}/linx-llvm-binary-release-win-musl/bin")
set(_musl "${HISPARK_TOOLS}/cc_riscv32_musl_fp_win/sysroot")

set(CMAKE_C_COMPILER "${_llvm}/clang.exe")
set(CMAKE_C_COMPILER_TARGET riscv32-linux-musl)
set(CMAKE_AR "${_llvm}/llvm-ar.exe")
set(CMAKE_RANLIB "${_llvm}/llvm-ranlib.exe")
set(CMAKE_SYSROOT "${_musl}")
set(CMAKE_C_FLAGS_INIT "-march=rv32imfc -mabi=ilp32f")
