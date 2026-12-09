#pragma once

#include <juce_core/juce_core.h>

namespace ObjectAudioFixture
{
// Two successive frames from the same synthetic five-channel sine, each carrying
// the authored top-rear bed, surround/height trim and right-slot exemption.
inline constexpr auto frameBase64 =
    "C3cA1z6HwAAghCEIQhCEIFQHwAK6uri6urogoKCICAgD8/Pyvq75h3uGOi62CDfuuQb92BmPZ+AEHnsNTJiH/8QnvsUne2o6"
    "022IpYQGuECrAqq1TzAKIxInTbXIFLI1PrtFs3Jr78Qnfb2pwLqSyapQ316Kr04bj4Unfb2pwLsICtHtuNFLCBSwYBEpOMAp"
    "8+rvnz5+ppqa76TRPH8iQ6758+fPjQBrHj+Vn758+rvj2QYH7+d66WmqfPj9IEDKx++zl8+fPhxHf52fU3z58+rvgZxDgSTk"
    "A23GzbaOQaikwZmNuC2jRErbWK+7IAPbeqwrGWcNgOkEh5idUnjtPsXdPSEkN7Bh5xDQ1NQLxFiSRKltX4V7qCYbWZSboTj7"
    "P9EEk1aNKIoQ9ISFCMkI0NTU1Gj85/k9AKMiLUFZdo7s5oEj05srpiCsBL/hwRMMjWEpIRw2NDOHx6eA7wXb0r5asHcUWWpA"
    "yxDw121qJoLag7piOBxgAAAAAAAAAPb/AFg4ACcazIAgAQAQiQAhMAARCAEgFDRH+gADjIAgAJAEQAAQEBXAVAAUAAAFYnoi";
inline constexpr auto nextFrameBase64 =
    "C3cA1z6HwAAgYxjGMYxjGFYHwAFokLB8fkIXCIoHpCSBsdn9vq76u+fOD+fPb58SAx/Pj6uWAJ/PnV8aAE/PnV8MT+fOD6GA"
    "Bf5P4qSEILbXA7fO3a0fwP22uAB3A8wd3nv/ttYAAfwL0MyBijYXEM7iNDwgsLC8FxUVgkIiMERESgiIiJ+E9DupQNAba/4H"
    "sB0hIAjA21wf//r/w+SAIBtrA//cftLmh8bbPhPOj5XeEDA8Pg8BAkAAMGgyOgEAAQGZ9XfOJ4vhzvWGQD7QyQXquOXsPg4/"
    "DhcBTs+Bl35Hyt0oxmsBqT0VoYFVWBVVgVVbbNFgUZwSg7g564uUY1RlRkiZy4sPw+BQuhGgQUAxF+uM4lRlUtODudow388f"
    "k8NV788cHddwyVhNac2BkYRaYa6MbtZCMixdrJTsBsYCUCEBAQQgICCEBAQQgICCEBAQY+fPnz59/zq+fPnx/zq+fPnx/zq+"
    "fPnx/zq+fPnx/zq+fPnwAAAAAAAAAOceAFg4ACcazIAgAQAQiQAhMAARCAEgFDRH+gADjIAgAJAEQAAQEBXAVAAUAAAFYnoi";

// Same synthetic carrier as frameBase64. Two dynamic points at (0,18/62,0)
// and (47/62,31/62,1) target the left wide and right top side respectively.
inline constexpr auto wideAndTopSideBase64 =
    "C3cA1z6HwAAghCEIQhCEIFQHwAK6uri6urogoKCICAgD8/Pyvq75h3uGOi62CDfuuQb92BmPZ+AEHnsNTJiH/8QnvsUne2o6"
    "022IpYQGuECrAqq1TzAKIxInTbXIFLI1PrtFs3Jr78Qnfb2pwLqSyapQ316Kr04bj4Unfb2pwLsICtHtuNFLCBSwYBEpOMAp"
    "8+rvnz5+ppqa76TRPH8iQ6758+fPjQBrHj+Vn758+rvj2QYH7+d66WmqfPj9IEDKx++zl8+fPhxHf52fU3z58+rvgZxDgSTk"
    "A23GzbaOQaikwZmNuC2jRErbWK+7IAPbeqwrGWcNgOkEh5idUnjtPsXdPSEkN7Bh5xDQ1NQLxFiSRKltX4V7qCYbWZSboTj7"
    "P9EEk1aNKIoQ9ISFCMkI0NTU1Gj85/k9AKMiLUFZdo7s5oEj05srpiCsBL/hwRMMjWEpIRw2NDOHx6eA7wXb0r5asHcUWWpA"
    "yxDw121qJoLag7piOBxgAAAAAAAAAPb/AAAAAFg4ACQazIAgANAYIyAAIgJQCAb3/hADjIAgAJAEQAAQEBXAVAAUAAAFAne0";

// 48 kHz, 15 access units of 1536 samples. Two objects move from the wide
// pair to top front, side and rear, then rear surrounds. The five poses repeat
// three times with 512-sample ramps and continuous JOC sequence numbers.
inline juce::MemoryBlock movingProgramme()
{
    // The sine carrier is shared. Only the metadata, sequence and CRC differ.
    constexpr const char* tails[] {
        "AAAAAFg4ACQazIAgANAYIyAAYgJQCAfkoBADjIAgAJAEQAAQEBXAVAAUAAAFAlc0",
        "AAAAAFg4ACQazIAgANAYIyAAYnofCAb0PhADjIAgAJAEQAAwEBXAVAAUAAAFAkZp",
        "AAAAAFg4ACQazIAgANAYIyAAYnv/CAb3/hADjIAgAJAEQABQEBXAVAAUAAAFAoJ6",
        "AAAAAFg4ACQazIAgANAYIyAAYn3fCAb7vhADjIAgAJAEQABwEBXAVAAUAAAFAiK9",
        "AAAAAFg4ACQazIAgANAYIyAAYgfQCAfvoBADjIAgAJAEQACQEBXAVAAUAAAFAiFo",
        "AAAAAFg4ACQazIAgANAYIyAAYgJQCAfkoBADjIAgAJAEQACwEBXAVAAUAAAFAt8H",
        "AAAAAFg4ACQazIAgANAYIyAAYnofCAb0PhADjIAgAJAEQADQEBXAVAAUAAAFAh5H",
        "AAAAAFg4ACQazIAgANAYIyAAYnv/CAb3/hADjIAgAJAEQADwEBXAVAAUAAAFAgpJ",
        "AAAAAFg4ACQazIAgANAYIyAAYn3fCAb7vhADjIAgAJAEQAEQEBXAVAAUAAAFAhrS",
        "AAAAAFg4ACQazIAgANAYIyAAYgfQCAfvoBADjIAgAJAEQAEwEBXAVAAUAAAFAukl",
        "AAAAAFg4ACQazIAgANAYIyAAYgJQCAfkoBADjIAgAJAEQAFQEBXAVAAUAAAFAsdX",
        "AAAAAFg4ACQazIAgANAYIyAAYnofCAb0PhADjIAgAJAEQAFwEBXAVAAUAAAFAtYK",
        "AAAAAFg4ACQazIAgANAYIyAAYnv/CAb3/hADjIAgAJAEQAGQEBXAVAAUAAAFAjIm",
        "AAAAAFg4ACQazIAgANAYIyAAYn3fCAb7vhADjIAgAJAEQAGwEBXAVAAUAAAFApLh",
        "AAAAAFg4ACQazIAgANAYIyAAYgfQCAfvoBADjIAgAJAEQAHQEBXAVAAUAAAFArEL",
    };
    juce::MemoryOutputStream carrier, programme;
    juce::Base64::convertFromBase64 (carrier, frameBase64);
    for (const auto* tail : tails)
    {
        programme.write (carrier.getData(), 384);
        juce::Base64::convertFromBase64 (programme, tail);
    }
    return programme.getMemoryBlock();
}
}
