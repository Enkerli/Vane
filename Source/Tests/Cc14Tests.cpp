#include <juce_core/juce_core.h>
#include "MIDI/Cc14.h"

// ── 14-bit CC pairing ─────────────────────────────────────────────────────
// CC n (0–31) + CC n+32 = one control at 14 bits. See Source/MIDI/Cc14.h.
class Cc14Tests : public juce::UnitTest
{
public:
    Cc14Tests() : juce::UnitTest ("Cc14", "Vane") {}

    void runTest() override
    {
        beginTest ("7-bit controllers are unchanged");
        {
            Cc14Pairer p; Cc14Pairer::Out o[2];
            expectEquals (p.process (1, 2, 127, o), 1);
            expectEquals (o[0].cc, 2);
            expectWithinAbsoluteError (o[0].value, 1.0f, 1e-6f);
            expectEquals (p.process (1, 2, 64, o), 1);
            expectWithinAbsoluteError (o[0].value, 64.0f / 127.0f, 1e-6f);
        }

        beginTest ("MSB + LSB combine into the MSB's control");
        {
            Cc14Pairer p; Cc14Pairer::Out o[2];
            p.process (5, 2, 64, o);
            expectEquals (p.process (5, 34, 100, o), 2);
            expectEquals (o[0].cc, 34);                    // raw LSB still stored
            expectEquals (o[1].cc, 2);
            expectWithinAbsoluteError (o[1].value, (64 * 128 + 100) / 16383.0f, 1e-6f);
            expect (p.isPairedLsb (5, 34));
            expect (! p.isPairedLsb (1, 34));              // per channel
        }

        beginTest ("once 14-bit, the MSB alone does not jump");
        {
            Cc14Pairer p; Cc14Pairer::Out o[2];
            p.process (1, 2, 64, o); p.process (1, 34, 127, o);
            const float before = o[1].value;               // 64,127
            p.process (1, 2, 65, o);                       // next MSB, LSB not yet
            expect (o[0].value > before);                  // rises, no drop to 65/127 scale mismatch
            expect (o[0].value - before < 2.0f / 127.0f);
        }

        beginTest ("full scale is 1.0 either way");
        {
            Cc14Pairer p; Cc14Pairer::Out o[2];
            p.process (1, 2, 127, o); p.process (1, 34, 127, o);
            expectWithinAbsoluteError (o[1].value, 1.0f, 1e-6f);
        }

        beginTest ("an LSB with no MSB yet is just a control");
        {
            Cc14Pairer p; Cc14Pairer::Out o[2];
            expectEquals (p.process (1, 40, 10, o), 1);
            expectEquals (o[0].cc, 40);
            expect (! p.isPairedLsb (1, 40));
        }
    }
};

static Cc14Tests cc14Tests;
