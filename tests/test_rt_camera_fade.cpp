// Compile the real RT draw-time policy against a command-list recorder.
#include "rt_raster_effects.h"
#include <atomic>
#include <cassert>
#include <vector>
struct ID3D12PipelineState {};
struct ID3D12GraphicsCommandList {
    std::vector<uint64_t> bound;
    void SetPipelineState(ID3D12PipelineState* p){bound.push_back(reinterpret_cast<uint64_t>(p));}
} raw;
namespace reshade::api {
struct command_list {
    int get_device(){return 1;}
    auto* get_native(){return &raw;}
};
}
struct Graphics {
    uint64_t gfx_pso=100,effective=100;
    uint64_t gfx_restore() const {return effective;}
} gfx;
struct Targets {
    bool valid=true,has_dsv=true;
    uint64_t dsv=1;
    unsigned rtv_count=7;
    uint64_t rtv[8]={1,2,3,4,5,6,7};
} rt;
using List=reshade::api::command_list;
auto& CmdGfx(List*){return gfx;}
auto& CmdRt(List*){return rt;}
uint64_t layout=8,ready=200;
uint64_t CmdGfxLayout(List*){return layout;}
bool active=true,g_decensor=true,writes=true;
std::atomic<bool> g_rt_user_disabled{},g_rt_reloading{};
bool WwmiRtPackActive() noexcept {return active;}
uint64_t PsoDecensorVariant(int,uint64_t pso){assert(pso==100);return ready;}
void PsoBoundHashes(uint64_t,uint64_t* vs,uint64_t* ps,uint64_t* gs){*vs=1;*ps=2;*gs=0;}
RtRasterEffects RtReadRasterEffects(uint64_t pso,uint8_t attached,bool known,bool dsv,uint64_t expected){
    assert(known&&dsv&&pso==100);
    RtRasterEffects e{};
    if(expected!=8)return e;
    e.color_mask=writes?(attached&1):0;
    e.standard_pixel_shape=true;
    e.color=e.color_mask?RtColorKnowledge::KnownMask:RtColorKnowledge::KnownZero;
    return e;
}
namespace logger {void event(const char*,...){}}
#include "rt_camera_fade.inc"

int main(){
    List l;
    const auto check=[&]{return RtCameraFadeVariant(&l,gfx.gfx_restore());};
    assert(check()==200);
    active=false;assert(!check());active=true;
    g_decensor=false;assert(!check());g_decensor=true;
    g_rt_user_disabled=true;assert(!check());g_rt_user_disabled=false;
    g_rt_reloading=true;assert(!check());g_rt_reloading=false;
    layout=9;assert(!check());layout=8;
    ready=0;assert(!check());ready=200;
    gfx.effective=300;assert(!check());assert(!RtCameraFadeVariant(&l,100));gfx.effective=100;
    rt.valid=false;assert(!check());rt.valid=true;
    rt.dsv=0;assert(!check());rt.dsv=1;
    for(auto n:{0,1,2,3}){rt.rtv_count=n;assert(!check());}
    rt.rtv_count=7;
    writes=false;assert(!check());writes=true;
    rt.rtv[0]=0;assert(!check());rt.rtv[0]=1;
    for(auto route:{RtFadeRoute::native,RtFadeRoute::hybrid,RtFadeRoute::private_stream}){
        raw.bound.clear();
        {RtCameraFadeScope issue(&raw,100,check(),route);
            assert(raw.bound.size()==1&&raw.bound[0]==200);
            assert(gfx.gfx_pso==100&&gfx.gfx_restore()==100);}
        assert(raw.bound.size()==2&&raw.bound[1]==100);
    }
    raw.bound.clear();
    {RtCameraFadeScope issue(&raw,300,0,RtFadeRoute::private_stream);}
    assert(raw.bound.size()==1&&raw.bound[0]==300);
}
