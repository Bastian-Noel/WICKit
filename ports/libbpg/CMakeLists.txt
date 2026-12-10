# libbpg 0.9.8 encoder only (OmniCodec overlay port): bpgenc.c + jctvc_glue.cpp + the JCTVC HM
# encoder, file lists from the upstream Makefile (USE_JCTVC=y, USE_X265 not set).
cmake_minimum_required(VERSION 3.20)
project(libbpg C CXX)

find_package(PNG REQUIRED)
find_package(JPEG REQUIRED)

# jctvc_glue.cpp uses designated initializers (C++20 in MSVC); the HM sources still use
# std::binary_function and friends, removed from the default MSVC library since C++17.
set(CMAKE_CXX_STANDARD 20)
set(J ${CMAKE_CURRENT_SOURCE_DIR}/jctvc)

set(JCTVC_SOURCES
    ${J}/TLibEncoder/SyntaxElementWriter.cpp ${J}/TLibEncoder/TEncSbac.cpp
    ${J}/TLibEncoder/TEncBinCoderCABACCounter.cpp ${J}/TLibEncoder/TEncGOP.cpp
    ${J}/TLibEncoder/TEncSampleAdaptiveOffset.cpp ${J}/TLibEncoder/TEncBinCoderCABAC.cpp
    ${J}/TLibEncoder/TEncAnalyze.cpp ${J}/TLibEncoder/TEncEntropy.cpp ${J}/TLibEncoder/TEncTop.cpp
    ${J}/TLibEncoder/SEIwrite.cpp ${J}/TLibEncoder/TEncPic.cpp ${J}/TLibEncoder/TEncRateCtrl.cpp
    ${J}/TLibEncoder/WeightPredAnalysis.cpp ${J}/TLibEncoder/TEncSlice.cpp ${J}/TLibEncoder/TEncCu.cpp
    ${J}/TLibEncoder/NALwrite.cpp ${J}/TLibEncoder/TEncCavlc.cpp ${J}/TLibEncoder/TEncSearch.cpp
    ${J}/TLibEncoder/TEncPreanalyzer.cpp
    ${J}/TLibVideoIO/TVideoIOYuv.cpp
    ${J}/TLibCommon/TComWeightPrediction.cpp ${J}/TLibCommon/TComLoopFilter.cpp
    ${J}/TLibCommon/TComBitStream.cpp ${J}/TLibCommon/TComMotionInfo.cpp ${J}/TLibCommon/TComSlice.cpp
    ${J}/TLibCommon/ContextModel3DBuffer.cpp ${J}/TLibCommon/TComPic.cpp
    ${J}/TLibCommon/TComRdCostWeightPrediction.cpp ${J}/TLibCommon/TComTU.cpp ${J}/TLibCommon/TComPicSym.cpp
    ${J}/TLibCommon/TComPicYuv.cpp ${J}/TLibCommon/TComYuv.cpp ${J}/TLibCommon/TComTrQuant.cpp
    ${J}/TLibCommon/TComInterpolationFilter.cpp ${J}/TLibCommon/ContextModel.cpp
    ${J}/TLibCommon/TComSampleAdaptiveOffset.cpp ${J}/TLibCommon/SEI.cpp ${J}/TLibCommon/TComPrediction.cpp
    ${J}/TLibCommon/TComDataCU.cpp ${J}/TLibCommon/TComChromaFormat.cpp ${J}/TLibCommon/Debug.cpp
    ${J}/TLibCommon/TComRom.cpp ${J}/TLibCommon/TComPicYuvMD5.cpp ${J}/TLibCommon/TComRdCost.cpp
    ${J}/TLibCommon/TComPattern.cpp ${J}/TLibCommon/TComCABACTables.cpp
    ${J}/libmd5/libmd5.c
    ${J}/TAppEncCfg.cpp ${J}/TAppEncTop.cpp ${J}/program_options_lite.cpp
)

add_library(bpgenc STATIC bpgenc.c jctvc_glue.cpp ${JCTVC_SOURCES})
target_include_directories(bpgenc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${J})
target_compile_definitions(bpgenc PRIVATE USE_JCTVC BPGENC_NO_MAIN WIN32 _CRT_SECURE_NO_WARNINGS
                                          _CRT_NONSTDC_NO_WARNINGS _HAS_AUTO_PTR_ETC=1
                                          _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS _SILENCE_ALL_CXX20_DEPRECATION_WARNINGS
                                          "CONFIG_BPG_VERSION=\"0.9.8\"")
target_link_libraries(bpgenc PRIVATE PNG::PNG JPEG::JPEG)
if(MSVC)
    target_compile_options(bpgenc PRIVATE /W0 /utf-8 /bigobj)
endif()

install(TARGETS bpgenc ARCHIVE DESTINATION lib)
install(FILES bpgenc.h libbpg.h bpgenc_api.h DESTINATION include/libbpg)
