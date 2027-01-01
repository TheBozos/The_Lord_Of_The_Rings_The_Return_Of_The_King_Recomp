#pragma once
#include "bozo/host/free_host.h"
#include "bozo/libs/pad.h"
#include "rotk_port.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace rotk
{
    // --remote, for tests (tools/play/rotk_play.py): another program plays, in lockstep. When the frames it asked for have
    // ended, the game prints "@ <frame> <address of EE RAM in this process>" and waits for a line on standard input:
    //   p <buttons, hex> <lx> <ly> <rx> <ry> <frames>   player 1's pad for that many frames (PadButton bits; sticks 0-255)
    //   o <the same>                                    player 2's, kept until changed; does not go on
    //   s <file> / l <file>                             saves / loads a state at the next safe point; does not go on
    //   w                                               ends the level, won, at the next frame (as --win-at); does not go on
    //   q                                               ends the run (as does the end of the input)
    // The other program reads the game's memory in this process; it writes nothing there.
    class RemotePad final : public bozo::libs::PadInput
    {
    public:
        explicit RemotePad(bozo::host::FreeHost &host) : host_(host) {}
        void read(uint32_t, int player, bozo::libs::PadInputState &out) override
        {
            if (player < 0 || player > 1)
                return;
            out.connected = true;
            out.buttons = pads_[player].buttons;
            out.lx = pads_[player].lx, out.ly = pads_[player].ly, out.rx = pads_[player].rx, out.ry = pads_[player].ry;
            for (size_t i = 0; i < out.pressure.size(); ++i)
                out.pressure[i] = out.buttons & bozo::libs::kPadPressureOrder[i] ? 255 : 0;
        }
        // The game's thread, at each frame's end.
        void frame(uint64_t f)
        {
            if (left_ > 0 && --left_ > 0)
                return;
            std::printf("@ %llu %llu\n", static_cast<unsigned long long>(f),
                        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(host_.eeRam())));
            std::fflush(stdout);
            char line[1024];
            while (std::fgets(line, sizeof line, stdin))
            {
                line[std::strcspn(line, "\r\n")] = 0;
                unsigned b = 0, s[4] = {128, 128, 128, 128}, n = 1;
                if ((line[0] == 'p' || line[0] == 'o') && std::sscanf(line + 1, "%x %u %u %u %u %u", &b, s, s + 1, s + 2, s + 3, &n) >= 1)
                {
                    pads_[line[0] == 'o'] = {static_cast<uint16_t>(b), static_cast<uint8_t>(s[0]), static_cast<uint8_t>(s[1]),
                                             static_cast<uint8_t>(s[2]), static_cast<uint8_t>(s[3])};
                    if (line[0] == 'o')
                        continue;
                    left_ = n ? n : 1;
                    return;
                }
                if (line[0] == 's' && line[1] == ' ')
                    host_.requestSave(line + 2);
                else if (line[0] == 'l' && line[1] == ' ')
                    host_.requestLoad(line + 2);
                else if (line[0] == 'w')
                    winNow();
                else if (line[0] == 'q')
                    break;
            }
            left_ = UINT32_MAX;
            host_.requestStop();
        }

    private:
        struct Pad
        {
            uint16_t buttons = 0;
            uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
        };
        bozo::host::FreeHost &host_;
        Pad pads_[2];
        uint32_t left_ = 0;
    };
}
