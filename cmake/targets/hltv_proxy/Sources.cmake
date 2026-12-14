# Authoritative CMake build definition; edit this file directly.
target_sources(hltv_proxy PRIVATE
  "${CSE_SDK_DIR}/common/image_codec.cpp"
  "${CSE_SDK_DIR}/common/steam_service.cpp"
  "${CSE_SDK_DIR}/HLTV/common/BaseClient.cpp"
  "${CSE_SDK_DIR}/HLTV/common/BitBuffer.cpp"
  "${CSE_SDK_DIR}/HLTV/common/byteorder.cpp"
  "${CSE_SDK_DIR}/HLTV/common/common.cpp"
  "${CSE_SDK_DIR}/HLTV/common/DemoFile.cpp"
  "${CSE_SDK_DIR}/HLTV/common/DirectorCmd.cpp"
  "${CSE_SDK_DIR}/HLTV/common/InfoString.cpp"
  "${CSE_SDK_DIR}/HLTV/common/mathlib.cpp"
  "${CSE_SDK_DIR}/HLTV/common/munge.cpp"
  "${CSE_SDK_DIR}/HLTV/common/NetAddress.cpp"
  "${CSE_SDK_DIR}/HLTV/common/NetChannel.cpp"
  "${CSE_SDK_DIR}/HLTV/common/random.cpp"
  "${CSE_SDK_DIR}/HLTV/common/md5.cpp"
  "${CSE_SDK_DIR}/HLTV/Proxy/DemoClient.cpp"
  "${CSE_SDK_DIR}/HLTV/Proxy/hltv.cpp"
  "${CSE_SDK_DIR}/HLTV/Proxy/Master.cpp"
  "${CSE_SDK_DIR}/HLTV/Proxy/Proxy.cpp"
  "${CSE_SDK_DIR}/HLTV/Proxy/ProxyClient.cpp"
  "${CSE_SDK_DIR}/HLTV/Proxy/Status.cpp"
  "${CSE_SDK_DIR}/HLTV/Proxy/FakeClient.cpp"
  "${CSE_SDK_DIR}/HLTV/Core/private/common/BaseSystemModule.cpp"
  "${CSE_SDK_DIR}/HLTV/Core/private/common/ObjectDictionary.cpp"
  "${CSE_SDK_DIR}/common/ObjectList.cpp"
  "${CSE_SDK_DIR}/common/TokenLine.cpp"
  "${CSE_SDK_DIR}/HLTV/Core/private/public/interface.cpp"
  "${CSE_SDK_DIR}/HLTV/Director/Director.cpp"
)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set_property(SOURCE "${CSE_SDK_DIR}/HLTV/Core/private/common/BaseSystemModule.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hltv_proxy PRIVATE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp")
endif()
