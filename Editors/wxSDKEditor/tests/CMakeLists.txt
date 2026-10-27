add_executable(wxSDKEditorModelTests
  EditorTreeModelTests.cpp
  EditorDocumentTests.cpp
  EditorViewportControllerTests.cpp
  EditorPreviewSceneTests.cpp
  EditorTreePresenterTests.cpp
  EditorToolControllerTests.cpp
  EditorMetadataTests.cpp
  EditorObjectLibraryTests.cpp
  EditorStaticMeshTests.cpp
  EditorRenderBatchTests.cpp
  EditorMaterialTests.cpp
  EditorTestObjectFiles.h
  EditorSceneProbeTests.cpp
  EditorSceneCompressionTests.cpp
  EditorHistoricalSceneDocumentTests.cpp
  EditorHistoricalObjectBodyDecoderTests.cpp
  EditorHistoricalSceneConversionTests.cpp
  EditorHistoricalOriginIntegrityTests.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/editor_app/EditorTreePresenter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../include/editor_app/EditorTreePresenter.h"
  ${XR_WX_SDK_EDITOR_MODEL_SOURCES}
  ${XR_WX_SDK_EDITOR_MODEL_HEADERS}
)

target_include_directories(wxSDKEditorModelTests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../include"
)

set_target_properties(wxSDKEditorModelTests PROPERTIES
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED YES
  CXX_EXTENSIONS NO
  RUNTIME_OUTPUT_DIRECTORY "${XRAY_RUNTIME_DIR}"
  PDB_OUTPUT_DIRECTORY     "${XRAY_OUTPUT_ROOT}/pdb"
)

foreach(config IN ITEMS Debug Release RelWithDebInfo MinSizeRel Mixed)
  string(TOUPPER "${config}" config_upper)
  set_target_properties(wxSDKEditorModelTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_${config_upper} "${XRAY_RUNTIME_DIR}"
    PDB_OUTPUT_DIRECTORY_${config_upper}     "${XRAY_OUTPUT_ROOT}/pdb"
  )
endforeach()

if(MSVC)
  target_compile_options(wxSDKEditorModelTests PRIVATE /W4 /permissive- /EHsc /GR)
endif()

if(BUILD_XR_WX_SDK_EDITOR AND WIN32)
  # The production D3D11 renderer plus the wx-free model it consumes.  Shared
  # by the offscreen WARP integration tests and the headless benchmark so both
  # exercise exactly the shaders, input layout and instancing the editor uses.
  add_library(wxSDKEditorRenderTestSupport STATIC
    ${XR_WX_SDK_EDITOR_MODEL_SOURCES}
    ${XR_WX_SDK_EDITOR_MODEL_HEADERS}
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/editor_render/d3d11/EditorD3D11Renderer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/editor_render/d3d11/EditorD3D11Renderer.h")
  target_include_directories(wxSDKEditorRenderTestSupport PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../include")
  target_link_libraries(wxSDKEditorRenderTestSupport PUBLIC d3d11 dxgi d3dcompiler)
  set_target_properties(wxSDKEditorRenderTestSupport PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)

  add_executable(wxSDKEditorD3D11Tests
    EditorD3D11IntegrationTests.cpp
    EditorD3D11TexturedTests.cpp
    EditorTestObjectFiles.h)
  target_link_libraries(wxSDKEditorD3D11Tests PRIVATE wxSDKEditorRenderTestSupport)
  add_executable(wxSDKEditorRenderBenchmark
    EditorRenderBenchmark.cpp
    EditorViewTrace.cpp
    EditorViewTrace.h)
  target_link_libraries(wxSDKEditorRenderBenchmark PRIVATE wxSDKEditorRenderTestSupport)
  # Read-only production audit of surfaces, UVs, materials and textures.
  add_executable(wxSDKEditorMaterialAudit
    EditorMaterialAudit.cpp)
  target_link_libraries(wxSDKEditorMaterialAudit PRIVATE wxSDKEditorRenderTestSupport)
  foreach(target IN ITEMS wxSDKEditorD3D11Tests wxSDKEditorRenderBenchmark
      wxSDKEditorMaterialAudit)
    set_target_properties(${target} PROPERTIES
      CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO
      RUNTIME_OUTPUT_DIRECTORY "${XRAY_RUNTIME_DIR}")
    foreach(config IN ITEMS Debug Release RelWithDebInfo MinSizeRel Mixed)
      string(TOUPPER "${config}" config_upper)
      set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${config_upper} "${XRAY_RUNTIME_DIR}")
    endforeach()
  endforeach()
  if(MSVC)
    foreach(target IN ITEMS wxSDKEditorRenderTestSupport wxSDKEditorD3D11Tests
        wxSDKEditorRenderBenchmark wxSDKEditorMaterialAudit)
      target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc /GR)
    endforeach()
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
      foreach(target IN ITEMS wxSDKEditorD3D11Tests wxSDKEditorRenderBenchmark wxSDKEditorMaterialAudit)
        target_link_options(${target} PRIVATE /LARGEADDRESSAWARE)
      endforeach()
    endif()
  endif()
endif()
