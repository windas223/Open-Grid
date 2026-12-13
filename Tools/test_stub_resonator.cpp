// Test builds compile the engine without JUCE: the Resonator module (juce_dsp SIMD) is left out of the catalogue.
#include "SGNode.h"
namespace sg { void registerResonatorModules (Registry&) {} }
