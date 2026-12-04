// The title's Direct3D 8 calls drawn with Direct3D 12
#pragma once
#include "d3d/backend/BackendTypes.hpp"
#include "d3d/backend/DisplayQueue.hpp"
#include "d3d/backend/ObjectMotion.hpp"
#include "d3d/backend/TemporalView.hpp"
#include <blackout/FrameGeneration.hpp>

namespace gpu::d3d12
{

    class D3D12Backend final : public Backend
    {
    public:
        bool Init(uint32_t width, uint32_t height) override;
        void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) override;
        void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override;
        void drawInternal(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices);
        void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override;
        void Present(const Surface& front) override;
        void Sync(uint32_t data, uint32_t size) override;
        void SyncLate(uint32_t data) override;
        bool DeliverLate(uint32_t data) override;
        void RecordLate(uint32_t data) override;
        void Flush() override;
        void SetGamma(const uint8_t* ramp) override;
        void WaitGpuFrame(uint64_t n) override;

    private:
        void deferRelease(ComPtr<ID3D12Resource> r)
        {
            currentFrame().Garbage.push_back(std::move(r));
        }

        D3D12_CPU_DESCRIPTOR_HANDLE targetView(const Target& t)
        {
            return cpu(m_RTVHeap.Get(), t.view, m_RTVInc);
        }

        struct Frame
        {
            ComPtr<ID3D12CommandAllocator> Alloc;
            ComPtr<ID3D12Resource> Upload;
            uint8_t* Map = nullptr;
            uint64_t Used = 0;
            uint64_t Fence = 0;
            std::vector<ComPtr<ID3D12Resource>> Garbage;
            std::vector<ComPtr<IUnknown>> OutputReferences;
            std::unordered_map<std::uint64_t, std::shared_ptr<void>> VideoLeases;
            uint32_t SRV = 0;
        };

        struct Alloc
        {
            ID3D12Resource* Res;
            uint64_t Off;
            uint8_t* CPU;
            D3D12_GPU_VIRTUAL_ADDRESS GPU;
        };

        Alloc upload(uint64_t size, uint64_t align = 256);

        Frame& currentFrame()
        {
            return m_Frames[m_Frame % Frames];
        }

        uint32_t allocSRVSlots(uint32_t n);

        D3D12_CPU_DESCRIPTOR_HANDLE cpu(ID3D12DescriptorHeap* h, uint32_t i, uint32_t inc)
        {
            auto c = h->GetCPUDescriptorHandleForHeapStart();
            c.ptr += size_t(i) * inc;
            return c;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE gpu(ID3D12DescriptorHeap* h, uint32_t i, uint32_t inc)
        {
            auto g = h->GetGPUDescriptorHandleForHeapStart();
            g.ptr += uint64_t(i) * inc;
            return g;
        }

        void transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want);
        void begin();
        void submit(bool wait);
        void waitFence(uint64_t value);
        void setFullViewport(uint32_t w, uint32_t h);
        void setBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h);

        // a surface's place in targets_: its key, console size and entry, end when it has none
        struct TargetSlot
        {
            uint32_t Data;
            uint64_t Key;
            uint32_t Gw;
            uint32_t Gh;
            std::unordered_map<uint64_t, Target>::iterator It;
            bool Sized; // the entry is there at the surface's size
        };

        Target* findTarget(const Surface& s, bool depth);
        Target* ensureTarget(const Surface& s, bool depth);
        // ensureTarget's steps, in call order
        TargetSlot findTargetSlot(const Surface& s, bool depth);
        void releaseTarget(std::unordered_map<uint64_t, Target>::iterator it);
        bool createTargetResource(Target& t);
        bool createTargetView(Target& t);
        // uploadTarget, then its step
        void uploadTarget(Target& t, const Surface& s);
        ComPtr<ID3D12Resource> createPixelTexture(const std::vector<uint8_t>& px, uint32_t pitch, uint32_t w, uint32_t h);

        void blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], const BlitOptions& o);
        uint32_t ensureBlitSamplers();
        void drawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot, std::optional<uint32_t> sampler_slot = {});
        ID3D12Resource* feedbackTexture(Target& t);
        ID3D12Resource* flat(Target& t, D3D12_RESOURCE_STATES*& st);
        uint32_t samples(uint32_t want);

        // pass, then its step
        void drawPass(ID3D12PipelineState* pipeline, D3D12_CPU_DESCRIPTOR_HANDLE view, uint32_t width, uint32_t height, ID3D12Resource* const textures[3], const DXGI_FORMAT formats[3], const float constants[8], float blend);
        bool pass(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8], float blend);
        ID3D12PipelineState* ensurePassPipeline(const char* hlsl, const char* vs_entry, const char* entry, DXGI_FORMAT rtv, float blend);
        bool bindTargets(const State& s);
        bool depthCopy(const State& s);
        bool depthPass(ID3D12Resource* src, uint32_t src_samples, D3D12_CPU_DESCRIPTOR_HANDLE dh, uint32_t w, uint32_t h, uint32_t samples);
        ID3D12PipelineState* ensureDepthCopyPipeline(bool ms, uint32_t samples);
        Target* m_DrawRt = nullptr; // the draw's targets, the bound ones go when a texture's copy is drawn
        Target* m_DrawDs = nullptr;
        // Draw, in call order, each callee right after its caller
        bool assembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices, Assembled& a);
        void ensureVertexShader(const State& s, const Assembled& a, DrawShaders& sh);
        bool bindStageTexturesAndTargets(const State& s, DrawTextures& stages);
        ID3D12Resource* bindTexture(const State& s, int stage, DrawTextures& stages);
        ID3D12Resource* bindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, DrawTextures& stages);
        ID3D12Resource* bindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi, DrawTextures& stages);
        bool createTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, uint64_t key);
        void uploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p, const uint32_t* colours, bool same);
        ID3D12Resource* bindVideoTexture(const TextureDesc& descriptor);
        void uploadTextureLevel(Tex& tx, uint32_t f, uint32_t l, std::span<const uint8_t> px, uint32_t pitch);
        void uploadSubresource(ID3D12Resource* resource, uint32_t sub, std::span<const uint8_t> px, uint32_t pitch);
        ID3D12Resource* substituteFor(TextureSubstitute& substitute, const TextureDesc& d, const FormatInfo& fi, const uint8_t* guest, const uint32_t* colours);
        bool uploadSubstitute(TextureSubstitute& substitute, const blackout::TextureImage& image);
        void dropSubstitute(TextureSubstitute& substitute);
        void ensurePixelShader(const PixelKey& pk, DrawShaders& sh, const d3d::MaterialPrograms& materials);
        void buildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PSOKey& k);
        void keyDepthStencil(const State& s, const Assembled& a, PSOKey& k);
        ID3D12PipelineState* ensurePipeline(const PSOKey& k, ID3DBlob* vs, ID3DBlob* ps);
        void fillPipelineDesc(const PSOKey& k, ID3DBlob* vs, ID3DBlob* ps, D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) const;
        float targetScale() const; // host pixels per console pixel of the bound target
        float renderTargetShift(const State& s, const DrawShaders& sh) const;
        void uploadConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, GuestExtent size, DrawConstants& c);
        void fillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, DrawConstants& c);
        void fillTexelConstants(int i, const TextureDesc& d, const DrawTextures& stages, DrawConstants& c);
        void traceDraw(const State& state, uint32_t primitive, uint32_t count, const PSOKey& pipeline, const DrawConstants& constants, const DrawTextures& stages, const Assembled& vertices);
        void setTextureViewsAndSamplers(const State& s, DrawTextures& stages);
        uint32_t ensureStageSamplers(const State& s, const DrawTextures& stages);
        void setViewportScissor(const State& s, GuestExtent guest);
        void setBlendFactorStencilRef(const State& s);
        void drawGeometry(const Assembled& a);
        void issueDraw(const Assembled& a); // with the geometry bound
        // streams the world draw's positions out for the motion of what moves by itself
        void captureMotion(const State& s, const Assembled& a, const DrawShaders& sh, const PSOKey& k);
        ID3D12PipelineState* ensureCapturePipeline(PSOKey k, ID3DBlob* vs);
        void uploadVertexBuffers(const Assembled& a);
        // shaders by source hash: compile returns the bytecode and sets hash
        ID3DBlob* compile(const std::string& src, const char* entry, const char* profile, uint64_t& hash);
        // blit's pipeline
        ID3D12PipelineState* ensureBlitPipeline(DXGI_FORMAT rtv, bool over, uint32_t samples);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC fullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv) const;
        // Init, in order, each callee right after its caller
        bool createDevice();
        // the window's swap chain, made by the frame generator in use when there is one
        bool createSwapChain();
        // whether the generator took over making it
        bool createGeneratedSwapChain(const DXGI_SWAP_CHAIN_DESC1& description, ComPtr<IDXGISwapChain1>& swapChain);
        void createHeaps();
        uint32_t createHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible, ComPtr<ID3D12DescriptorHeap>& out);
        void createBackBufferViews();
        bool createRootSignature();
        void createFrames();
        void createGammaLUT();
        void loadSettings();
        // Present, in call order, each callee right after its caller
        void advanceTrace(const Surface& front);
        void updateHDRDisplay();
        void resizeSwap();
        bool resizeBackBuffers(uint32_t w, uint32_t h, DXGI_FORMAT fmt, DXGI_COLOR_SPACE_TYPE space);
        void uploadGammaRamp();
        void drawFrame(Target* t, uint32_t bi);
        ID3D12Resource* prepareShownFrame(Target* t);
        ID3D12Resource* applyFrameEffect(ID3D12Resource* input, DXGI_FORMAT format, uint32_t width, uint32_t height);
        bool buildFrameEffect(const blackout::FrameProgram& program, DXGI_FORMAT format, uint32_t width, uint32_t height);
        void releaseEffectTargets();
        bool createEffectImage(ComPtr<ID3D12Resource>& texture, const blackout::FrameImage& image);
        // the shown picture into a back buffer sized target, in the output in use, with or without the output passes
        void drawOutput(ID3D12Resource* r, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE destination, bool passes);
        void drawSDRFrame(ID3D12Resource* r, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE destination, bool passes);
        bool ensureOutTargets();
        bool createOutTarget(int i, DXGI_FORMAT fmt);
        void drawHDRFrame(ID3D12Resource* r, DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE destination, bool passes);
        void blitFrame(ID3D12Resource* r, DXGI_FORMAT format, DXGI_FORMAT rtv);
        void recordOutputPasses(D3D12_CPU_DESCRIPTOR_HANDLE destination);
        void recordScenePasses(const State& s, const blackout::SceneCamera& camera);

        // the world of the frame being drawn, once seen by an upscaler's frame
        struct World
        {
            Target *Colour{}, *Depth{};
            D3D12_VIEWPORT View{};
            bool Traced{}; // its motion is drawn
        };

        struct MotionConstants;

        // asks the upscaler what the frame about to be drawn needs
        void beginUpscaling();
        void releaseUpscaling();
        bool configureImage(Target& image, DXGI_FORMAT format, std::uint32_t width, std::uint32_t height, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
        bool motionPass(const char* entry, std::span<Target* const> images, const MotionConstants* constants);
        void keepWorld(Target& colour, Target& depth, const D3D12_VIEWPORT& view);
        void traceMotion(bool weapon);
        // over the camera's motion, that of every draw found in the frame before
        void traceObjects();
        // the finished scene in the target replaced by the upscaled one, at window resolution
        void upscale(Target& target);
        bool recordUpscaler(Target& colour, ID3D12Resource* source, D3D12_RESOURCE_STATES& state);
        // whether the draw belongs to the world an upscaler is given, which is drawn jittered
        bool jitters(const State& s) const;
        TemporalView m_TemporalView;
        World m_World;
        Target m_WorldDepth, m_FinalDepth, m_Motion, m_Upscaled;
        std::unordered_map<std::uint32_t, ComPtr<ID3D12PipelineState>> m_MotionPipelines;
        ObjectMotion m_ObjectMotion;
        std::unordered_map<std::uint64_t, ComPtr<ID3D12PipelineState>> m_CapturePsos;
        std::array<ComPtr<ID3D12PipelineState>, 2> m_ObjectPipelines; // by multisampled depth
        D3D12_RECT m_DrawScissor{};
        bool m_Jittered{}; // the draw being recorded
        // what output and scene passes borrow, context the backend
        static bool allocatePass(void* context, std::uint64_t size, std::uint32_t alignment, blackout::FrameUpload& allocation);
        static void retainPass(void* context, IUnknown* object);
        std::uint64_t m_SceneRevision{ UINT64_MAX };
        std::uint64_t m_ScenePresent{ UINT64_MAX }; // the present whose world has had its passes
        std::vector<std::weak_ptr<const blackout::ScenePass>> m_ScenePasses;
        std::uint64_t m_OutputRevision{ UINT64_MAX };
        std::shared_ptr<const blackout::HDRGrading> m_HDRGrading;
        std::shared_ptr<const blackout::TargetResampling> m_TargetResampling;
        std::string m_HDRSource;
        std::vector<std::weak_ptr<const blackout::OutputPass>> m_OutputPasses;

        // the world an upscaler was given, kept for the frame generator until its present
        struct ShownWorld
        {
            std::optional<blackout::UpscaleFrame> Frame;
            ID3D12Resource* Picture{}; // upscaled, before anything is drawn over it
        };

        // between frames: the swap chain becomes the generator's or the host's own as asked
        void updateFrameGeneration();
        // releases the swap chain and, once it is gone, what the generator made for it
        void releaseSwapChain();
        // before a present through the generator's swap chain, its steps after it
        void generateFrames(std::uint32_t bi);
        ID3D12Resource* drawHUDLess();
        std::shared_ptr<const blackout::FrameGenerator> m_Generator; // the one whose swap chain is in use
        std::weak_ptr<const blackout::FrameGenerator> m_Refused;     // not asked again until it stops wanting
        ShownWorld m_Shown;
        ComPtr<ID3D12Resource> m_HUDLess;
        D3D12_RESOURCE_STATES m_HUDLessState{ D3D12_RESOURCE_STATE_RENDER_TARGET };

        D3D12_CPU_DESCRIPTOR_HANDLE hudLessView()
        {
            return outView(OutTargets);
        }

        D3D12_CPU_DESCRIPTOR_HANDLE outView(int i)
        {
            return cpu(m_RTVHeap.Get(), RTVCount + Frames + i, m_RTVInc);
        }

        void releaseOldTextures();
        void resetFrame();
        void countFPS();
        void applySettings();

        ComPtr<ID3D12Resource> shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt, uint32_t w, uint32_t h, const ShrinkOptions& o = {});
        bool readBack(ID3D12Resource* res, uint32_t w, uint32_t h, std::vector<uint8_t>& out);

        static blackout::TraceTarget traceTarget(Target* target);
        blackout::TraceReadback traceReadback();
        void readTraceImage(Target& target, float scale, void* context, blackout::TraceReadback::Pixels receive);

        // Clear's arguments past the state
        struct ClearArgs
        {
            uint32_t Count;
            const uint8_t* Rects;
            uint32_t Flags;
            uint32_t Color;
            float Z;
            uint32_t Stencil;
        };

        void clearTarget(Target& t, const State& s, const ClearArgs& c, std::vector<D3D12_RECT>& rs);

        // Copy's guest lists: count src_rects, dst_points 0 or one per rect
        struct CopyList
        {
            uint32_t Count;
            uint32_t SrcRects;
            uint32_t DstPoints;
        };

        void copyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l);
        void copyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t, const CopyList& l);

        // the target as a guest sized BGRA copy source, and the shrunk copy that holds it when it is not one already
        struct CopySource
        {
            ID3D12Resource* Res;
            ComPtr<ID3D12Resource> Down;
        };

        CopySource prepareCopySource(Target& t, const ShrinkOptions& o);
        // RecordLate's steps, under late_lock_
        struct Late;
        void resetLate(Late& l, const Target& t);
        ID3D12Resource* prepareLateSource(Target& t, Late& l);
        void recordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src);

        ComPtr<IDXGIFactory4> m_Factory;
        ComPtr<ID3D12Device> m_Dev;
        ComPtr<ID3D12CommandQueue> m_Queue;
        HWND m_Window{};
        ComPtr<IDXGISwapChain3> m_Swap;
        UINT m_SwapFlags = 0;
        DisplayQueue m_Display;
        ComPtr<ID3D12Resource> m_Bb[Frames];
        ComPtr<ID3D12Fence> m_Fence;
        HANDLE m_Event = nullptr;
        uint64_t m_FenceValue = 0;
        Frame m_Frames[Frames];
        uint64_t m_Frame = 0;
        ComPtr<ID3D12GraphicsCommandList> m_Cl;
        ComPtr<ID3D12DescriptorHeap> m_SRVHeap;
        ComPtr<ID3D12DescriptorHeap> m_SmpHeap;
        ComPtr<ID3D12DescriptorHeap> m_RTVHeap;
        ComPtr<ID3D12DescriptorHeap> m_DSVHeap;
        uint32_t m_SRVInc = 0;
        uint32_t m_SmpInc = 0;
        uint32_t m_RTVInc = 0;
        uint32_t m_DSVInc = 0;
        std::vector<uint32_t> m_FreeRTV;
        std::vector<uint32_t> m_FreeDSV;
        ComPtr<ID3D12RootSignature> m_Root;
        std::unordered_map<uint64_t, ComPtr<ID3DBlob>> m_Blobs;
        std::unordered_map<uint64_t, uint64_t> m_ShaderSrc; // vertex and pixel program keys to source hash
        std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> m_Psos;
        std::unordered_map<uint64_t, uint32_t> m_Samplers;
        uint32_t m_SmpUsed = 0;
        std::unordered_map<uint64_t, Target> m_Targets;
        std::unordered_map<uint64_t, Tex> m_Textures; // by data address, a P8 texture's with its palette's above
        std::shared_ptr<const blackout::VideoTexture> m_VideoProvider;
        std::shared_ptr<const blackout::VideoSurfaceProvider> m_VideoSurfaces;
        Tex m_VideoTexture;
        std::shared_ptr<const blackout::TextureReplacements> m_Replacements;
        uint64_t m_ReplacementRevision{};
        uint64_t m_ReplacementArrivals{};
        uint64_t m_SubstituteBytes{}; // copied this frame
        uint64_t m_VideoSerial{}, m_LastVideoPresent{};
        std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> m_BlitPsos;
        bool m_RepeatFrame = false; // the frame being recorded is not to be shown
        bool m_HoldRequested = false, m_HoldOverlay = false, m_Holding = false;
        uint64_t m_HoldCanvasFrame = UINT64_MAX;
        ComPtr<ID3D12Resource> m_HeldScene;
        D3D12_RESOURCE_STATES m_HeldSceneState = D3D12_RESOURCE_STATE_COPY_DEST;
        Target m_HoldCanvas;
        void releaseHeldScene();
        void drawOverHeldScene(const State& s, bool enabled);
        void selectSurfaceDensity(Target& target, bool foreground, bool discard);
        bool exchangeSurface(Target& target, PresentationSurface& storage, bool discard);
        void releaseAlternate(PresentationSurface& storage);
        std::unordered_map<Target*, PresentationSurface> m_PresentationSurfaces;
        std::uint32_t m_ForegroundTarget{};
        bool configureCanvas(Target& canvas, std::uint32_t width, std::uint32_t height, std::uint32_t samples, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
        void readLayerSampling();
        void readOutputPolicy();
        void composeHDRSource(const char* grading);
        ID3D12Resource* sceneBackground(Target& target, D3D12_RESOURCE_STATES*& state);
        bool m_IncludeForeground = true;
        bool m_SceneEffect = false;
        bool m_ScenePending = false;
        std::shared_ptr<const blackout::FrameEffect> m_FrameProvider;
        const blackout::FrameProgram* m_FrameProgram{};
        void copyToCanvas(ID3D12Resource* source, D3D12_RESOURCE_STATES& state, Target& canvas);
        D3D12_VIEWPORT presentationViewport() const;
        std::shared_ptr<const blackout::RenderTrace> m_Trace;
        ComPtr<ID3D12Resource> m_LUT;
        D3D12_RESOURCE_STATES m_LUTState = D3D12_RESOURCE_STATE_COPY_DEST;
        uint8_t m_Ramp[768] = {};
        bool m_RampDirty = false;
        bool m_Gamma = false;
        Target* m_BoundRt = nullptr;
        Target* m_BoundDs = nullptr;
        uint32_t m_GuestW = 640;
        uint32_t m_GuestH = 480;
        uint32_t m_BbW = 0;
        uint32_t m_BbH = 0;
        float m_Scale = 1.0f;
        std::shared_ptr<const blackout::RasterSampling> m_RasterSampling;
        uint32_t m_MSAA = 1;    // samples in use
        uint32_t m_MSAASet = 0; // the setting they came from
        uint32_t m_DrawList = UINT32_MAX;

        // surfaces locked without a wait: copies in flight, the newest finished one goes to guest memory
        struct Late
        {
            ComPtr<ID3D12Resource> Rb[Frames];
            ComPtr<ID3D12Resource> Down;
            D3D12_RESOURCE_STATES DownState = D3D12_RESOURCE_STATE_COPY_SOURCE;
            uint64_t Fence[Frames] = {};
            uint64_t Frame[Frames] = {};
            uint64_t Delivered = 0;
            uint32_t Gw = 0;
            uint32_t Gh = 0;
            uint32_t RowPitch = 0;
            uint32_t Next = 0;
        };

        std::unordered_map<uint32_t, Late> m_Late;
        std::mutex m_LateLock;                                 // DeliverLate runs on the title's thread
        std::atomic<uint64_t> m_PresentsSeen{ 0 };             // presents_ for DeliverLate
        std::atomic<uint64_t> m_PresentFence[Frames + 1] = {}; // by presents_, for WaitGpuFrame
        Assembled m_Asm;                                       // kept between draws for its buffers
        bool m_Tearing = false;
        // HDR10 output: the window's display, the output asked and in use, the frame and panel targets it draws first
        HMONITOR m_HDRMon = nullptr;
        bool m_HDRDisplay = false;
        bool m_HDRWant = false;
        bool m_HDROut = false;
        float m_PaperNits = DefaultPaperNits;
        float m_PeakNits = DefaultPeakNits;
        ComPtr<ID3D12Resource> m_Out[OutTargets];
        D3D12_RESOURCE_STATES m_OutState[OutTargets] = {};
        uint32_t m_OutW = 0;
        uint32_t m_OutH = 0;

        struct EffectTarget
        {
            ComPtr<ID3D12Resource> Texture;
            D3D12_RESOURCE_STATES State = D3D12_RESOURCE_STATE_RENDER_TARGET;
            DXGI_FORMAT Format{};
            D3D12_CPU_DESCRIPTOR_HANDLE View{};
            ID3D12PipelineState* Pipeline{};
        };

        std::vector<EffectTarget> m_EffectTargets;
        std::vector<ComPtr<ID3D12Resource>> m_EffectImages;
        ComPtr<ID3D12DescriptorHeap> m_EffectViews;
        std::shared_ptr<const blackout::FrameEffect> m_EffectProvider;
        const blackout::FrameProgram* m_EffectProgram{};
        uint32_t m_EffectWidth{}, m_EffectHeight{};
        DXGI_FORMAT m_EffectFormat{};
        bool m_EffectReady{};
        uint64_t m_Presents = 0;
        std::chrono::steady_clock::time_point m_FPST = std::chrono::steady_clock::now();
        uint64_t m_FPSN = 0;
    };

} // namespace gpu::d3d12
