// Checks that the client library and the options page accept only a complete client service.
#include "cse_client_features_api.h"

#include <cassert>
#include <cstring>

using namespace cse::clientfeatures;

namespace {
std::uint32_t CSE_ABI_CALL Count() {
    return 0;
}

const char* CSE_ABI_CALL Name(std::uint32_t) {
    return nullptr;
}

bool CSE_ABI_CALL State(const char*, FeatureState*) {
    return false;
}

bool CSE_ABI_CALL ReadFog(FogState*) {
    return false;
}

constexpr ClientFeaturesApi kComplete{sizeof(ClientFeaturesApi), ClientFeaturesVersion, Count, Name, State, ReadFog};
ClientFeaturesApi service = kComplete;

void* Factory(const char* name, int*) {
    return std::strcmp(name, "CSEClientFeatures001") == 0 ? &service : nullptr;
}

void* EmptyFactory(const char*, int*) {
    return nullptr;
}
}

int main() {
    static_assert(sizeof(FeatureState) == 16 && sizeof(FogState) == 68);
    assert(QueryClientFeatures(nullptr) == nullptr && QueryClientFeatures(EmptyFactory) == nullptr);
    assert(QueryClientFeatures(Factory) == &service);
    service.size = sizeof(ClientFeaturesApi) - 1;
    assert(QueryClientFeatures(Factory) == nullptr);
    service = kComplete;
    service.version = ClientFeaturesVersion + 1;
    assert(QueryClientFeatures(Factory) == nullptr);
    service = kComplete;
    service.Count = nullptr;
    assert(QueryClientFeatures(Factory) == nullptr);
    service = kComplete;
    service.Name = nullptr;
    assert(QueryClientFeatures(Factory) == nullptr);
    service = kComplete;
    service.State = nullptr;
    assert(QueryClientFeatures(Factory) == nullptr);
    service = kComplete;
    service.Fog = nullptr;
    assert(QueryClientFeatures(Factory) == nullptr);
    return 0;
}
