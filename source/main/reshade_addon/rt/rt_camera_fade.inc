// A4 is a draw-time pixel change, not a different RT program identity.
// Compare the final selected PSO with the owner of the native Bayer clone:
// never substitute a different material, layout, UID or custom blend PSO.
extern bool WwmiRtPackActive() noexcept;
extern std::atomic<bool> g_rt_user_disabled;
static uint64_t RtCameraFadeVariant(reshade::api::command_list* list,uint64_t selected){
    if(!g_decensor||!selected||!WwmiRtPackActive()||g_rt_user_disabled.load(std::memory_order_acquire)||
       g_rt_reloading.load(std::memory_order_acquire))return 0;
    const auto& graphics=CmdGfx(list);
    if(selected!=graphics.gfx_pso||selected!=graphics.gfx_restore())return 0;
    const auto& rt=CmdRt(list);
    if(!rt.valid||!rt.has_dsv||!rt.dsv||rt.rtv_count<4||rt.rtv_count>8)return 0;
    const uint64_t layout=CmdGfxLayout(list);
    if(!layout)return 0;
    const uint64_t variant=PsoDecensorVariant(list->get_device(),selected);
    if(!variant)return 0;
    // A masked depth/stencil pass can bind seven targets but write none.
    // Consult the native clone only after a proven Bayer patch is ready.
    uint8_t attached=0;
    for(unsigned i=0;i<rt.rtv_count;++i)if(rt.rtv[i])attached|=uint8_t(1u<<i);
    const auto e=RtReadRasterEffects(selected,attached,true,true,layout);
    return e.color==RtColorKnowledge::KnownMask&&e.standard_pixel_shape&&e.color_mask?variant:0;
}

enum class RtFadeRoute {native,hybrid,private_stream};
struct RtCameraFadeScope {
    ID3D12GraphicsCommandList* const cl;
    const uint64_t original,issued;
    const RtFadeRoute route;
    RtCameraFadeScope(ID3D12GraphicsCommandList* list,uint64_t selected,uint64_t variant,RtFadeRoute path)
        :cl(list),original(selected),issued(variant?variant:selected),route(path){
        cl->SetPipelineState(reinterpret_cast<ID3D12PipelineState*>(issued));
    }
    ~RtCameraFadeScope(){
        if(issued==original)return;
        cl->SetPipelineState(reinterpret_cast<ID3D12PipelineState*>(original));
        static std::atomic<bool> seen[3]{};
        auto& noted=seen[static_cast<unsigned>(route)];
        if(!noted.load(std::memory_order_relaxed)&&!noted.exchange(true,std::memory_order_relaxed)){
            uint64_t vs,ps,gs;
            PsoBoundHashes(original,&vs,&ps,&gs);
            logger::event("RT-A4 route=%s owner=%llx ps=%016llx issued=%llx restored=%llx",
                route==RtFadeRoute::native?"native":route==RtFadeRoute::hybrid?"hybrid":"private",
                (unsigned long long)original,(unsigned long long)ps,(unsigned long long)issued,(unsigned long long)original);
        }
    }
};
