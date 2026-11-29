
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

        // Selection is by ARCHITECTURE first, VRAM only as a tie-break.
        // VRAM alone picks wrong: measured on this machine llvmpipe reports
        // 32.6 GB (it counts shared system memory) against the 5080's real
        // 17.0 GB, so a biggest-VRAM rule lands on the SOFTWARE renderer.
        // Architecture is the honest signal - NRI fills it from
        // VkPhysicalDeviceProperties::deviceType, and the probe confirmed
        // DISCRETE for the 5080, INTEGRATED for the iGPU, SOFTWARE for llvmpipe.
        //
        // Rank, best first: DISCRETE > INTEGRATED > VIRTUAL > SOFTWARE > UNKNOWN.
        // VIRTUAL above SOFTWARE because a remote-desktop GPU still has real
        // hardware behind it; SOFTWARE is the last resort that always exists.
        static auto rank = [](nri::Architecture a) -> uint32_t {
            switch (a) {
                case nri::Architecture::DISCRETE:   return 4;
                case nri::Architecture::INTEGRATED: return 3;
                case nri::Architecture::VIRTUAL:    return 2;
                case nri::Architecture::SOFTWARE:   return 1;
                default:                            return 0;
            }
        };

        uint32_t bestRank = 0;
        uint64_t bestVram = 0;
        for (uint32_t i = 0; i < adapterCount; i++) {
            bool real = (aDesc[i].supportedGraphicsAPIs & nri::GraphicsAPI::VK) != 0;
            // PRIu64 is the portable format for a uint64_t, so the argument
            // needs no cast. %llu would work but only because uint64_t happens
            // to be unsigned long long on this target - on a platform where it
            // is unsigned long, %llu reads the wrong width.
            OS::IO::O::log("Atmosphere", "Enumerate", "(%u) '%s' vram=%" PRIu64 " api=0x%x arch=%u %s", i, aDesc[i].name, aDesc[i].videoMemorySize, (unsigned)aDesc[i].supportedGraphicsAPIs, (unsigned)aDesc[i].architecture, real ? "USE" : "skip (no VK bit)");
        
            if (!real) continue;

            // Strictly greater, so the FIRST adapter of the best class wins and
            // a tie is broken by VRAM rather than by array order.
            uint32_t r = rank(aDesc[i].architecture);
            if (r > bestRank || (r == bestRank && aDesc[i].videoMemorySize > bestVram)) {
                bestRank = r;
                bestVram = aDesc[i].videoMemorySize;
                chosenAdapter = i;
            }
        }

        if (chosenAdapter == UINT32_MAX) {
            OS::IO::O::log("Atmosphere", "Enumerate", "No Vulkan adapter found");
            return false;
        }

        // Name the winner explicitly. The per-adapter lines above only say which
        // ones were ELIGIBLE, so without this the actual pick has to be inferred
        // from the ranking rule - and a wrong pick then shows up much later as a
        // slow frame or a crash, not here.
        OS::IO::O::log("Atmosphere", "Enumerate", "Chosen adapter [%u] '%s'",
                       chosenAdapter, aDesc[chosenAdapter].name);

        return true;

    }
}