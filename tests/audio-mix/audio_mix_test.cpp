#include "audio_mix.h"
#include <cassert>
#include <cmath>
#include <iostream>
int main() {
    using camswap::mix16;
    assert(camswap::mono(0,20000)==10000);
    assert(camswap::mono(-32768,-32768)==-32768);
    assert(mix16(0,camswap::mono(0,20000))==4000);
    using camswap::mix_float;
    assert(mix16(10000,0)==6000);
    assert(mix16(0,10000)==4000);
    assert(mix16(10000,10000)==10000);
    assert(mix16(32767,32767)==32767);
    assert(mix16(-32768,-32768)==-32768);
    assert(mix16(-10000,10000)==-2000);
    assert(std::fabs(mix_float(.5f,.25f)-.4f)<1e-6f);
    assert(mix_float(1.f,1.f)==1.f);
    assert(mix_float(-1.f,-1.f)==-1.f);
    // Opposite-sign peaks and quiet live/video independently remain bounded.
    for (int i=-32768;i<=32767;i+=127) {
        for (int j=-32768;j<=32767;j+=127) {
            assert(mix16(static_cast<int16_t>(i),static_cast<int16_t>(j))==(3*i+2*j)/5);
        }
    }
    assert(mix16(10000,0,80,20)==8000);
    assert(mix16(0,10000,80,20)==2000);
    assert(mix16(-32768,-32768,100,100)==-32768);
    assert(mix_float(1,1,100,100)==1);
    assert(mix16(123,456,0,0)==0);
    std::cout << "Native mix: 17 checks plus exhaustive stepped range passed\n";
}
