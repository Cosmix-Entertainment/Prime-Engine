
#include "Atmosphere.hpp"
#include <cstdint>
#include <cinttypes>


namespace Prime::Atmosphere {

    bool C::Initialize() {
        Prime::OS::IO::O::log("Atmosphere", "Initialize", "Atmosphere Initializing");
        bool result = Enumerate();
        return result;
    }
    
    void C::Deinitialize() {

    }

    bool C::Enumerate() {

        uint32_t adapterCount = aDescriptionCount;

        nri::Result result = nri::nriEnumerateAdapters(aDesc, adapterCount, nri::GraphicsAPI::VK);
        
        if (result == nri::Result::OUT_OF_MEMORY) {
            OS::IO::O::log("Atmosphere", "Enumerate", "Need '%u' adapters, have '%d'", adapterCount, aDescriptionCount);
            return false;
        }

        if (result != nri::Result::SUCCESS) {
            OS::IO::O::log("Atmosphere", "Enumerate", "nriEnumerateAdapters failed ('%d')", (int)result);
            return false;
        }

        uint64_t bestVram = 0;
        for (uint32_t i = 0; i < adapterCount; i++) {
            bool real = (aDesc[i].supportedGraphicsAPIs & nri::GraphicsAPI::VK) != 0;
            // PRIu64 is the portable format for a uint64_t, so the argument
            // needs no cast. %llu would work but only because uint64_t happens
            // to be unsigned long long on this target - on a platform where it
            // is unsigned long, %llu reads the wrong width.
            OS::IO::O::log("Atmosphere", "Enumerate", "(%u) '%s' vram=%" PRIu64 " api=0x%x %s", i, aDesc[i].name, aDesc[i].videoMemorySize, (unsigned)aDesc[i].supportedGraphicsAPIs, real ? "USE" : "skip (no VK bit)");
        
            if (!real) continue;

            if (aDesc[i].videoMemorySize > bestVram) {
                bestVram = aDesc[i].videoMemorySize;
                chosenAdapter = i;
            }
        }

        if (chosenAdapter == UINT32_MAX) {
            OS::IO::O::log("Atmosphere", "Enumerate", "No Vulkan adapter found");
            return false;
        }

        return true;

    }
}