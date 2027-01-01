#include "openosc/ui/scope/cvbs_samples.hpp"
#include <unity.h>
#include <vector>
#include <random>
using namespace openosc;
using namespace openosc::scope;
namespace {
void compare(const FrameView &f,Channel channel,unsigned first,unsigned count,unsigned offset=0) {
    std::vector<int16_t> out(count+4,1234),expected(count);
    auto cursor=f.cursor(channel,first); unsigned n=0;
    TEST_ASSERT_EQUAL_UINT32(count,cursor.run(count,[&](int16_t v){expected[n++]=v;}));
    TEST_ASSERT_TRUE(plot::cvbs_samples::read(f,channel,first,count,out.data()+offset));
    if(count)TEST_ASSERT_EQUAL_INT16_ARRAY(expected.data(),out.data()+offset,count);
    for(unsigned i=0;i<offset;++i)TEST_ASSERT_EQUAL_INT16(1234,out[i]);
    for(unsigned i=offset+count;i<out.size();++i)TEST_ASSERT_EQUAL_INT16(1234,out[i]);
}
void byte_banks() {
    std::mt19937 random(703);
    // Non-multiple-of-16 rings, all bank/head/tail alignments, signed rails,
    // real 63/127 levels and repairable bus glitches at both record edges.
    for(unsigned ring : {17u,63u,256u,1031u}) {
        const unsigned words=((ring+3)/4+1)/2;
        std::vector<uint16_t> bank[4]; const uint16_t *p[4];
        for(unsigned c=0;c<4;++c) {
            bank[c].resize(words); p[c]=bank[c].data();
            for(auto &v:bank[c])v=uint16_t(random());
        }
        for(unsigned c=0;c<4;++c) {
            auto *b=reinterpret_cast<uint8_t*>(bank[c].data());
            b[0]=c==1 ? 0x7f : 0; b[1]=c==2 ? 0x3f : 0;
        }
        for(unsigned ch:{0u,1u}) for(uint32_t origin:{0u,1u,15u,31u,1030u,UINT32_MAX-11}) {
            FrameMetadata m; m.layout=Layout::FourByteBanks; m.ring=m.samples=ring;
            m.origin=origin; m.samplesPerSecond={140000000,11};
            m.channels[ch].enabled=true; m.channels[ch^1].enabled=false;
            FrameView f(m,p,words); TEST_ASSERT_TRUE(f.valid());
            for(unsigned first=0;first<std::min(ring,32u);++first) {
                compare(f,Channel(ch),first,ring-first,first&1);
                for(unsigned n:{0u,1u,15u,16u,17u,33u})
                    if(n<=ring-first)compare(f,Channel(ch),first,n);
            }
        }
    }
}
void other_layouts_and_bounds() {
    uint16_t bank[4][64]; const uint16_t *p[4]={bank[0],bank[1],bank[2],bank[3]};
    for(unsigned c=0;c<4;++c)for(unsigned i=0;i<64;++i)bank[c][i]=uint16_t((i*973+c*813)&65535);
    for(auto layout:{Layout::Linear,Layout::FourBanks,Layout::InterleavedCh1}) {
        FrameMetadata m; m.layout=layout; m.ring=m.samples=64; m.origin=UINT32_MAX-10;
        m.samplesPerSecond={140000000,11}; m.channels[0].enabled=true;
        m.channels[1].enabled=layout!=Layout::InterleavedCh1; m.interleaveOffset=layout==Layout::InterleavedCh1 ? 2 : 0;
        FrameView f(m,p,64); TEST_ASSERT_TRUE(f.valid());
        compare(f,Channel::Ch1,0,64);
        if(m.channels[1].enabled)compare(f,Channel::Ch2,13,42);
        int16_t dest[65];
        TEST_ASSERT_FALSE(plot::cvbs_samples::read(f,Channel::Ch1,1,64,dest));
        TEST_ASSERT_FALSE(plot::cvbs_samples::read(f,Channel::Ch1,UINT32_MAX,2,dest));
    }
    FrameView invalid; int16_t out;
    TEST_ASSERT_FALSE(plot::cvbs_samples::read(invalid,Channel::Ch1,0,1,&out));
}
}
void setUp() {}
void tearDown() {}
int main() { UNITY_BEGIN(); RUN_TEST(byte_banks); RUN_TEST(other_layouts_and_bounds); return UNITY_END(); }
