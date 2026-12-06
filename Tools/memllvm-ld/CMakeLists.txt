add_executable(memllvm-ld
  memllvm_ld.cpp
  ${CMAKE_SOURCE_DIR}/Tools/memllvm_pack.c
  ${CMAKE_SOURCE_DIR}/MemLLVM/MemLLVMUtils.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/SdkImportResolver.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/AutoMemoryPass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/StlStubPass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/GlobalLifecyclePass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/GlobalSectionPass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/GlobalPointerPass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/AutoLoadLibraryPass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/StackStringPass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/ApiResolvePass.cpp
  ${CMAKE_SOURCE_DIR}/MemLLVM/PassRegistry.cpp
)

target_compile_definitions(memllvm-ld PRIVATE
  ${LLVM_DEFINITIONS}
  MEMLLVM_PACK_AS_LIB=1
  MEMLLVM_STATIC_LINK=1
  _CRT_SECURE_NO_WARNINGS=1
)

target_include_directories(memllvm-ld PRIVATE
  ${LLVM_INCLUDE_DIRS}
  ${CMAKE_SOURCE_DIR}/Tools
  ${CMAKE_SOURCE_DIR}/MemLLVM
)

llvm_map_components_to_libnames(MEMLLVM_LD_LLVM_LIBS
  X86CodeGen
  X86AsmParser
  X86Desc
  X86Disassembler
  X86Info
  LTO
  DTLTO
  Passes
  CodeGen
  Core
  Support
  Option
  Object
  BinaryFormat
  DebugInfoDWARF
  DebugInfoPDB
  DebugInfoCodeView
  DebugInfoMSF
  WindowsDriver
  WindowsManifest
  LibDriver
  MC
  Target
  TargetParser
  Linker
  BitReader
  BitWriter
  Analysis
  TransformUtils
  ScalarOpts
  IPO
  InstCombine
  Vectorize
  AggressiveInstCombine
  Instrumentation
  Demangle
)

set(LLD_LIB_DIR "${LLVM_LIBRARY_DIRS}")
if (NOT LLD_LIB_DIR)
  get_filename_component(LLD_LIB_DIR "${LLVM_DIR}/../.." ABSOLUTE)
endif()

target_link_libraries(memllvm-ld PRIVATE
  "${LLD_LIB_DIR}/lldCOFF.lib"
  "${LLD_LIB_DIR}/lldCommon.lib"
  ${MEMLLVM_LD_LLVM_LIBS}
)

if (WIN32)
  target_link_libraries(memllvm-ld PRIVATE bcrypt version ntdll)
endif()

if (MSVC)
  target_compile_options(memllvm-ld PRIVATE /W3 /utf-8
    /wd4267 /wd4244 /wd4146 /wd4245 /wd4324 /wd4458)
endif()

add_custom_command(TARGET memllvm-ld POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:memllvm-ld>" "${CMAKE_SOURCE_DIR}/Tools/memllvm-ld.exe"
  COMMENT "Mirroring memllvm-ld.exe -> Tools/memllvm-ld.exe"
)
