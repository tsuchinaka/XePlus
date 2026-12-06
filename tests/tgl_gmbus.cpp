#include <cassert>
#include <cstdio>
#include <initializer_list>
#include "kern_tgl_gmbus.hpp"
#include "kern_tgl_hdmi_audio_model.hpp"
struct IO {
    unsigned time {},reads {},readyAt {},errorAt {};
    bool unavailable {};
    void delayUs(unsigned us) {assert(us==10);time+=us;}
    uint32_t readStatus() {++reads;return unavailable ? UINT32_MAX :
        errorAt && time>=errorAt ? 0x8600 : readyAt && time>=readyAt ? 0x8A00 : 0x8200;}
};
int main() {
    {IO io;io.readyAt=140;auto r=Display13GMBus::waitReady(io,0x8200);
     assert(r.value==0x8A00 && r.elapsedUs==140 && r.reads==14 && io.reads==14);}
    {IO io;io.readyAt=50000;auto r=Display13GMBus::waitReady(io,0x8200);
     assert(r.value==0x8A00 && r.elapsedUs==50000 && r.reads==5000);}
    {IO io;auto r=Display13GMBus::waitReady(io,0x8200);
     assert(r.value==0x8200 && r.elapsedUs==50000 && r.reads==5000);}
    {IO io;io.errorAt=90;auto r=Display13GMBus::waitReady(io,0x8200);
     assert(r.value==0x8600 && r.elapsedUs==90 && r.reads==9);}
    {IO io;io.unavailable=true;auto r=Display13GMBus::waitReady(io,0x8200);
     assert(r.value==UINT32_MAX && r.elapsedUs==10 && r.reads==1);}
    for(auto initial:{0x8800U,0x8600U,UINT32_MAX}) {
     IO io;auto r=Display13GMBus::waitReady(io,initial);assert(r.value==initial && !r.elapsedUs && !r.reads && !io.reads);}
    puts("PASS real GMBUS HW_RDY/NAK polling: delayed readiness, exact deadline, finite timeout, error/unavailable and already-ready fast paths.");
    using EDID=Display13GMBus::HDMI1080p;
    auto sum=[&](const uint8_t *p){unsigned s=0; for(int i=0;i<128;++i)s+=p[i]; return s;};
    const uint8_t *base = EDID::baseBlock();
    const uint8_t *ext = EDID::extensionBlock();
    assert((sum(base)&0xFF)==0 && (sum(ext)&0xFF)==0);
    assert((base[54] | (base[55]<<8))==14850);
    assert(base[126]==1 && ext[0]==0x02 && (ext[3]&0x40));
    assert(ext[4]==0x23 && ext[5]==0x09);
    assert(ext[11]==0x03 && ext[12]==0x0C && ext[13]==0x00);
    const uint8_t *block=nullptr;
    assert(EDID::block(0, block) && block==base);
    assert(EDID::block(0x80, block) && block==ext);
    assert(!EDID::block(1, block));
    uint8_t both[256]; memcpy(both, base, 128); memcpy(both+128, ext, 128);
    uint8_t eld[84] {}; uint32_t sads=0;
    const uint32_t eldLen = TGLHDMIAudioModel::buildEld(both, 256, true, eld, sizeof(eld), sads);
    assert(eldLen>=20 && sads==1 && (eld[5]>>4)==1);
    puts("PASS HDMI 1080p60 fallback EDID: checksum, clock, LPCM SAD, ELD.");
    using Spin=Display13GMBus::NakSpin;
    assert(!memcmp(Spin::edgeFind, Spin::edgeReplace, Spin::Edge));
    assert(Spin::edgeReplace[Spin::Edge]==0x90 && Spin::edgeReplace[Spin::Edge+1]==0x90);
    assert(Spin::count(nullptr, 32)==0);
    assert(Spin::count(Spin::edgeFind, sizeof(Spin::edgeFind)-1)==0);
    assert(Spin::count(Spin::edgeFind, sizeof(Spin::edgeFind))==1);
    const char *donor="/Library/Extensions/AppleIntelTGLGraphicsFramebuffer.kext/Contents/MacOS/AppleIntelTGLGraphicsFramebuffer";
    FILE *fp=fopen(donor,"rb");
    if(fp){
     assert(fseek(fp,0,SEEK_END)==0);
     long n=ftell(fp); assert(n>0x5467C); rewind(fp);
     auto image=new uint8_t[n]; assert(fread(image,1,n,fp)==(size_t)n); fclose(fp);
     assert(Spin::count(image+0x53A7C, Spin::Span)==4);
     assert(Spin::at(image+0x542D9) && Spin::at(image+0x543B3));
     assert(!memcmp(image+0x542D9+sizeof(Spin::edgeFind), Spin::dataTail, sizeof(Spin::dataTail)));
     assert(!memcmp(image+0x543B3+sizeof(Spin::edgeFind), Spin::stopTail, sizeof(Spin::stopTail)));
     delete[] image;
     puts("PASS NAK spin back-edges: four function edges, two failure sites cut by the 10-byte branch only.");
    } else puts("PASS NAK spin back-edges: JBE-only cut. Donor binary absent, site count not checked.");
}
