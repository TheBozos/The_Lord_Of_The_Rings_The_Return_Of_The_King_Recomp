// Return of the King's port: guest functions answered natively by address.
#include "rotk_port.h"

#include "rotk_audio.h"

namespace rotk
{
    namespace
    {
        // 0x1557f0(module id, arg bytes, args): stops a module and unloads it through two loadfile calls (0x120898,
        // 0x120aa0). The modules are native or were never needed: done at once, returns 1.
        void stopModule(uint8_t *, R5900Context *ctx, Runtime *)
        {
            ctx->r[2].ud[0] = 1;
            ret(ctx);
        }

        // sceIpuInit (0x1189b0): resets the IPU and loads its default matrices through its FIFO. There is no IPU (libmpeg
        // decodes natively); the game calls it at boot besides sceMpegInit.
        void ipuInit(uint8_t *, R5900Context *ctx, Runtime *) { ret(ctx); }
    }

    void install(Runtime &, bozo::port::Registry &registry)
    {
        installAudioOverrides(registry);
        installVu0(registry);
        installRender(registry);
        registry.registerFunction(0x1557f0, stopModule);
        registry.registerFunction(0x1189b0, ipuInit);
    }
}
