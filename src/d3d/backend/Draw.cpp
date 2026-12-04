// translation of one guest draw
#include "d3d/backend/D3D12Backend.hpp"

namespace gpu::d3d12
{

    namespace
    {

        // The game's 2D layer (menus, text, HUD) leaves oPos.w at 0: screen space. Clamped to 2^-64 its clip space
        // coordinates are near 1e-20 and AMD drops parts of those draws; w = 1 draws the same, as XYZRHW does
        std::string vertexProgram(const VertexShader& vs, uint16_t regs, uint64_t decode)
        {
            const std::string clamp = "    p.w = magclamp(p.w);\n";
            const std::string screen_space = "    p.w = p.w == 0 ? 1 : magclamp(p.w);\n";
            std::string src = VertexProgramHlsl(vs.program, regs, decode);
            size_t at = src.find(clamp);
            if (at != std::string::npos)
                src.replace(at, clamp.size(), screen_space);
            return src;
        }

        constexpr uint32_t s_CullCw = 0x900; // D3DCULL_CW

        DrawShaders classifyShaders(const State& s, const Assembled& a)
        {
            DrawShaders sh;
            // a shader made from a declaration alone (no program) is the fixed function pipeline on those inputs
            sh.Prog = (s.vs_handle & 1) && s.vs && !s.vs->program.empty();
            sh.FixedTransform = !sh.Prog && !a.pretransformed;
            if (!sh.Prog)
                sh.Fk = MakeFixedKey(s);
            return sh;
        }

        // the program's hash is cached in the guest shader object
        void ensureProgramHash(const State& s)
        {
            if (!s.vs->hash)
                s.vs->hash = Hash(s.vs->program.data(), s.vs->program.size() * 4) | 1;
        }

        // vertex shader cache key salts
        constexpr uint64_t s_DeclarationSalt = 0x10000; // fixed function seed, above the 16 bit register mask

        constexpr uint64_t s_PretransformedSalt = 0x5A5A; // screen space fixed function vertices, apart from untransformed

        uint64_t vertexKey(const State& s, const Assembled& a, const DrawShaders& sh)
        {
            uint64_t seed = sh.Prog ? s.vs->hash ^ a.regs : Hash(&s.vs_handle, 4, a.regs | s_DeclarationSalt);
            uint64_t vkey = Hash(&a.decode, 8, seed);
            if (!sh.Prog && a.pretransformed)
                vkey ^= s_PretransformedSalt;
            if (!sh.Prog)
                vkey = Hash(&sh.Fk, sizeof(sh.Fk), vkey);
            return vkey;
        }

        std::string vertexHLSL(const State& s, const Assembled& a, const DrawShaders& sh)
        {
            std::string src = sh.Prog ? vertexProgram(*s.vs, a.regs, a.decode) : FixedVertexHlsl(a.regs, a.pretransformed, a.decode, sh.Fk);
            return src;
        }

        constexpr uint64_t s_PixelKeySalt = 0x9E3779B97F4A7C15ull;
        constexpr uint64_t s_NearDepthSalt = 0xC2B2AE3D27D4EB4Full;

        // c-38, the viewport scale; its w the plane d3d8.cpp NearDepth set, 0 without
        constexpr uint32_t s_ViewportScaleRow = 58;

        bool nearDepth(const State& s)
        {
            return s.vsc[s_ViewportScaleRow][3] > 0;
        }

        // The pixel shader writes the depth. Past the near plane it is the rasterizer's, squeezed behind a small front share
        // of the range; nearer, the parts the plane would clip fill that share linearly in view depth (pos.w), in order
        std::string nearDepthHLSL(std::string src)
        {
            const std::string head = "float4 main(VOut i, bool front : SV_IsFrontFace) : SV_Target {\n";
            const std::string with_depth =
                "float4 main(VOut i, bool front : SV_IsFrontFace, out float depth : SV_Depth) : SV_Target {\n"
                "    const float front_share = 1.0 / 4096;\n"
                "    float plane = c[" +
                std::to_string(s_ViewportScaleRow) + "].w;\n"
                                                     "    float past = front_share + (1 - front_share) * i.pos.z;\n"
                                                     "    depth = i.pos.w < plane ? front_share * i.pos.w / plane : past;\n";
            size_t at = src.find(head);
            if (at != std::string::npos)
                src.replace(at, head.size(), with_depth);
            return src;
        }

        void keyBlend(const State& s, PSOKey& k)
        {
            k.Blend = simpleState(s, kMBlendEnable) != 0;
            if (k.Blend)
            {
                k.Src = simpleState(s, kMSrcBlend);
                k.Dst = simpleState(s, kMDestBlend);
                k.Op = simpleState(s, kMBlendOp);
            }
            uint32_t cw = simpleState(s, kMColorWriteEnable);
            // console ARGB bytes to D3D12 RGBA bits
            k.Wmask = ((cw >> 16) & 1) | ((cw >> 8) & 1) << 1 | (cw & 1) << 2 | ((cw >> 24) & 1) << 3;
        }

        constexpr float s_Depth24Max = 16777215.0f; // 2^24 minus 1: a 24 bit depth buffer's units per 1.0

        void keyRasterizer(const State& s, const Assembled& a, PSOKey& k)
        {
            uint32_t cull = s.rs[kRsCullMode];
            k.Cull = cull != 0 && a.topology == Topology::Triangles;
            k.Ccw = cull == s_CullCw; // culling clockwise leaves counter clockwise as the front
            k.Fill = s.rs[kRsFillMode];
            k.Unclipped = nearDepth(s);
        }

        // alpha test off: compare always, in Cmp() minus 1 terms like the enabled test
        constexpr float s_AlphaTestAlways = float(D3D12_COMPARISON_FUNC_ALWAYS - 1);

        void fillFogConstants(const State& s, DrawConstants& c)
        {
            if (!s.rs[kRsFogEnable])
                return;
            c.fog[0] = bits(s.rs[kRsFogStart]);
            c.fog[1] = bits(s.rs[kRsFogEnd]);
            c.fog[2] = bits(s.rs[kRsFogDensity]);
            c.fog[3] = float(s.rs[kRsFogTableMode]);
        }

        void fillSurfaceConstants(const State& s, GuestExtent size, DrawConstants& c)
        {
            c.surf[0] = float(size.W);
            c.surf[1] = float(size.H);
            c.surf[2] = 1.0f / s.zscale;
            color(s.rs[kRsFogColor], c.fog_color);
            c.misc[0] = float(simpleState(s, kMAlphaRef) & 0xFF);
            c.misc[1] = simpleState(s, kMAlphaTestEnable) ? float(cmp(simpleState(s, kMAlphaFunc)) - 1) : s_AlphaTestAlways;
            c.misc[2] = float(cmp(s.rs[kRsShadowFunc]) - 1);
            c.misc[3] = s.rs[kRsSpecularEnable] ? 1.0f : 0.0f;
        }

        void fillCombinerConstants(const State& s, DrawConstants& c)
        {
            for (int i = 0; i < 8; i++)
            {
                color(simpleState(s, kMPsConstant0 + i * 4), c.pc[i * 2]);
                color(simpleState(s, kMPsConstant1 + i * 4), c.pc[i * 2 + 1]);
            }
            color(simpleState(s, kMPsFinalConstant0), c.pc[16]);
            color(simpleState(s, kMPsFinalConstant1), c.pc[17]);
            color(s.rs[kRsTextureFactor], c.tfactor);
        }

        void matMul(const float* x, const float* y, float* o)
        {
            for (int r = 0; r < 4; r++)
            {
                for (int col = 0; col < 4; col++)
                {
                    o[r * 4 + col] = x[r * 4] * y[col] + x[r * 4 + 1] * y[4 + col] + x[r * 4 + 2] * y[8 + col] +
                                     x[r * 4 + 3] * y[12 + col];
                }
            }
        }

        // HLSL mul(row vector, matrix) with column major packing wants the transpose
        void transpose(const float* m, float* o)
        {
            for (int r = 0; r < 4; r++)
            {
                for (int col = 0; col < 4; col++) o[col * 4 + r] = m[r * 4 + col];
            }
        }

        void inverseTranspose3x3(const float* wv, float* n)
        {
            float det = wv[0] * (wv[5] * wv[10] - wv[6] * wv[9]) - wv[1] * (wv[4] * wv[10] - wv[6] * wv[8]) +
                        wv[2] * (wv[4] * wv[9] - wv[5] * wv[8]);
            float id = det != 0 ? 1.0f / det : 0.0f;
            for (int r = 0; r < 3; r++)
            {
                for (int col = 0; col < 3; col++)
                {
                    int r1 = (r + 1) % 3;
                    int r2 = (r + 2) % 3;
                    int c1 = (col + 1) % 3;
                    int c2 = (col + 2) % 3;
                    n[r * 4 + col] = (wv[r1 * 4 + c1] * wv[r2 * 4 + c2] - wv[r1 * 4 + c2] * wv[r2 * 4 + c1]) * id;
                }
            }
        }

        // D3DTRANSFORMSTATETYPE indices into s.transforms
        constexpr size_t s_TsView = 2;

        constexpr size_t s_TsProjection = 3;
        constexpr size_t s_TsTexture0 = 16;
        constexpr size_t s_TsWorld = 256;

        void fillTransformConstants(const State& s, GuestExtent size, DrawConstants& c)
        {
            uint32_t gw = size.W;
            uint32_t gh = size.H;
            // world, view, projection, then the viewport inside the target
            float wv[16];
            float wvp[16];
            matMul(s.transforms[s_TsWorld].data(), s.transforms[s_TsView].data(), wv);
            matMul(wv, s.transforms[s_TsProjection].data(), wvp);
            const auto& v = s.viewport;
            float sx = float(v.w) / gw;
            float sy = float(v.h) / gh;
            float ox = (2.0f * v.x + v.w) / gw - 1;
            float oy = 1 - (2.0f * v.y + v.h) / gh;
            float vpm[16] = { sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, v.max_z - v.min_z, 0, ox, oy, v.min_z, 1 };
            float full[16];
            matMul(wvp, vpm, full);
            transpose(full, c.wvp);
            transpose(wv, c.wv);
            // normals take the inverse transpose of the upper 3x3
            float n[16] = {};
            inverseTranspose3x3(wv, n);
            transpose(n, c.wvn);
            for (int t = 0; t < 4; t++) transpose(s.transforms[s_TsTexture0 + size_t(t)].data(), c.tm[t]);
        }

        // D3DLIGHT8 as floats: Type, Diffuse[4], Specular[4], Ambient[4], Position[3], Direction[3], Range, Falloff,
        // Attenuation0 to 2, Theta, Phi
        constexpr int s_LightFloats = 26;

        constexpr int s_LightDiffuse = 1;
        constexpr int s_LightSpecular = 5;
        constexpr int s_LightAmbient = 9;
        constexpr int s_LightPosition = 13;
        constexpr int s_LightDirection = 16;
        constexpr int s_LightRange = 19;
        constexpr int s_LightFalloff = 20;
        constexpr int s_LightAttenuation0 = 21;
        constexpr int s_LightAttenuation1 = 22;
        constexpr int s_LightAttenuation2 = 23;
        constexpr int s_LightTheta = 24;
        constexpr int s_LightPhi = 25;

        void lightToView(const std::array<uint32_t, s_LightFloats>& l, const float* vm, float (&o)[7][4])
        {
            float f[s_LightFloats];
            std::memcpy(f, l.data(), sizeof(f));
            for (int j = 0; j < 4; j++)
            {
                o[0][j] = f[s_LightDiffuse + j];
                o[1][j] = f[s_LightSpecular + j];
                o[2][j] = f[s_LightAmbient + j];
            }
            const float* pos = f + s_LightPosition;
            const float* dir = f + s_LightDirection;
            for (int j = 0; j < 3; j++)
            {
                o[3][j] = pos[0] * vm[j] + pos[1] * vm[4 + j] + pos[2] * vm[8 + j] + vm[12 + j];
                o[4][j] = dir[0] * vm[j] + dir[1] * vm[4 + j] + dir[2] * vm[8 + j];
            }
            o[3][3] = f[s_LightRange];
            o[4][3] = f[s_LightFalloff];
            o[5][0] = f[s_LightAttenuation0];
            o[5][1] = f[s_LightAttenuation1];
            o[5][2] = f[s_LightAttenuation2];
            o[6][0] = std::cos(f[s_LightTheta] * 0.5f);
            o[6][1] = std::cos(f[s_LightPhi] * 0.5f);
        }

        void fillLightConstants(const State& s, const FixedKey& fk, DrawConstants& c)
        {
            std::memcpy(c.mat, s.material.data(), sizeof(float) * 16);
            c.mat[4][0] = s.material[16];
            color(s.rs[kRsAmbient], c.amb);
            // lights to view space
            const float* vm = s.transforms[s_TsView].data();
            for (int i = 0; i < 8; i++)
            {
                if (!((fk.types >> (i * 2)) & 3))
                    continue;
                lightToView(s.lights[size_t(i)], vm, c.lt[i]);
            }
        }

        D3D12_SRV_DIMENSION nullViewDimension(uint8_t kind)
        {
            if (kind == kTexCube)
                return D3D12_SRV_DIMENSION_TEXTURECUBE;
            if (kind == kTex3D)
                return D3D12_SRV_DIMENSION_TEXTURE3D;
            return D3D12_SRV_DIMENSION_TEXTURE2D;
        }

        D3D_PRIMITIVE_TOPOLOGY primitiveTopology(const Assembled& a)
        {
            if (a.topology == Topology::Points)
                return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
            if (a.topology == Topology::Lines)
            {
                return a.strip ? D3D_PRIMITIVE_TOPOLOGY_LINESTRIP : D3D_PRIMITIVE_TOPOLOGY_LINELIST;
            }
            return a.strip ? D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        }

    } // namespace

    double perfMs(PerfClock::time_point t)
    {
        return std::chrono::duration<double, std::milli>(PerfClock::now() - t).count();
    }

    float bits(uint32_t v)
    {
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }

    void color(uint32_t argb, float* o)
    {
        o[0] = ((argb >> 16) & 255) / 255.0f;
        o[1] = ((argb >> 8) & 255) / 255.0f;
        o[2] = (argb & 255) / 255.0f;
        o[3] = (argb >> 24) / 255.0f;
    }

    D3D12_COMPARISON_FUNC cmp(uint32_t v)
    {
        uint32_t n = v >= 0x200 && v <= 0x207 ? v - 0x200 : 7;
        return D3D12_COMPARISON_FUNC(n + 1);
    }

    D3D12_TEXTURE_ADDRESS_MODE address(uint32_t v)
    {
        switch (v)
        {
        case 2:
            return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
        case 3:
        case 5:
            return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        case 4:
            return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
        default:
            return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        }
    }

    uint32_t sampleCount(const Target& t)
    {
        return t.res->GetDesc().SampleDesc.Count;
    }

    // sets sh.vh and sh.vs_code, compiling the shader on a cache miss
    void D3D12Backend::ensureVertexShader(const State& s, const Assembled& a, DrawShaders& sh)
    {
        auto vit = m_ShaderSrc.find(sh.Vkey);
        if (vit != m_ShaderSrc.end())
        {
            sh.Vh = vit->second;
            sh.VsCode = m_Blobs[sh.Vh].Get();
            return;
        }
        sh.VsCode = compile(vertexHLSL(s, a, sh), "main", "vs_5_0", sh.Vh);
        m_ShaderSrc[sh.Vkey] = sh.Vh;
    }

    // textures may have recorded copies that unbound the targets or moved them out of their target states
    bool D3D12Backend::bindStageTexturesAndTargets(const State& s, DrawTextures& stages)
    {
        auto perf_t = PerfClock::now();
        m_DrawRt = m_BoundRt;
        m_DrawDs = m_BoundDs;
        for (int i = 0; i < 4; i++) stages.Res[i] = bindTexture(s, i, stages);
        FramePerf.Bind += perfMs(perf_t);
        if (m_BoundRt != m_DrawRt || m_BoundDs != m_DrawDs)
            return bindTargets(s);
        if (m_BoundRt)
            transition(m_BoundRt->res.Get(), m_BoundRt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        if (m_BoundDs)
            transition(m_BoundDs->res.Get(), m_BoundDs->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        return true;
    }

    // sets sh.ph and sh.ps_code, compiling the shader on a cache miss
    void D3D12Backend::ensurePixelShader(const PixelKey& pk, DrawShaders& sh, const d3d::MaterialPrograms& materials)
    {
        // pixel shaders share the map with vertex shaders, the salt keeps their keys apart
        auto pit = m_ShaderSrc.find(sh.Pkey ^ s_PixelKeySalt);
        if (pit != m_ShaderSrc.end())
        {
            sh.Ph = pit->second;
            sh.PsCode = m_Blobs[sh.Ph].Get();
            return;
        }
        std::string src = materials.shaderSource(pk);
        if (sh.NearDepth)
            src = nearDepthHLSL(std::move(src));
        sh.PsCode = compile(src, "main", "ps_5_0", sh.Ph);
        m_ShaderSrc[sh.Pkey ^ s_PixelKeySalt] = sh.Ph;
    }

    void D3D12Backend::keyDepthStencil(const State& s, const Assembled& a, PSOKey& k)
    {
        k.Zen = s.rs[kRsZEnable] != 0;
        if (k.Zen)
        {
            k.Zwrite = simpleState(s, kMZWriteEnable) != 0;
            k.Zfunc = simpleState(s, kMZFunc);
        }
        k.Sten = s.rs[kRsStencilEnable] != 0;
        if (k.Sten)
        {
            k.Sfunc = simpleState(s, kMStencilFunc);
            k.Smask = simpleState(s, kMStencilMask) & 0xFF;
            k.Swmask = simpleState(s, kMStencilWriteMask) & 0xFF;
            k.Sfail = s.rs[kRsStencilFail];
            k.Szfail = simpleState(s, kMStencilZFail);
            k.Spass = simpleState(s, kMStencilPass);
        }
        // polygon offset: bias in depth buffer units, the target is always 24 bit; the slope is per console pixel,
        // and an upscaled target's pixels are smaller
        if (a.topology == Topology::Triangles && simpleState(s, kMSolidOffsetEnable))
        {
            k.Zbias = int32_t(std::lround(bits(simpleState(s, kMDepthOffset)) * s_Depth24Max / s.zscale));
            k.Zslope = bits(simpleState(s, kMSlopeScale)) * (m_BoundDs ? float(m_BoundDs->w) / m_BoundDs->gw : 1.0f);
        }
    }

    void D3D12Backend::buildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PSOKey& k)
    {
        std::memset(&k, 0, sizeof(k));
        k.Vs = vh;
        k.Ps = ph;
        k.Regs = a.regs;
        for (int r = 0; r < 16; r++)
        {
            if ((a.regs >> r) & 1)
            {
                const VertexElement& e = a.elements[size_t(r)];
                k.Elements[r] = e.format | uint32_t(e.buffer) << 8 | uint32_t(e.offset) << 16;
            }
        }
        k.Topo = uint32_t(a.topology);
        k.HasRt = m_BoundRt != nullptr;
        k.HasDs = m_BoundDs != nullptr;
        k.Rtfmt = m_BoundRt ? m_BoundRt->fmt : 0;
        uint32_t samples = sampleCount(m_BoundRt ? *m_BoundRt : *m_BoundDs);
        k.MSAA = samples > 1 ? samples : 0;
        keyBlend(s, k);
        if (k.HasDs)
            keyDepthStencil(s, a, k);
        keyRasterizer(s, a, k);
    }

    void D3D12Backend::fillTexelConstants(int i, const TextureDesc& d, const DrawTextures& stages, DrawConstants& c)
    {
        c.texsize[i][0] = float(d.width);
        c.texsize[i][1] = float(d.height);
        if (!stages.Rt[i])
            return;
        if (stages.Wide[i] > 0)
        {
            constexpr float mostSamples = 32;
            const auto& kernel = stages.Kernel[i];
            const float n = std::clamp(std::ceil(kernel.Footprint * stages.Wide[i] * kernel.Density), 1.0f, mostSamples);
            c.spread[i][0] = kernel.Footprint / (n * float(d.width));
            c.spread[i][1] = kernel.Footprint / (n * float(d.height));
            c.spread[i][2] = n;
        }
    }

    void D3D12Backend::fillTextureConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, DrawConstants& c)
    {
        for (int i = 0; i < 4; i++)
        {
            TextureDesc d;
            if (s.textures[size_t(i)] && Describe(s.textures[size_t(i)], d))
                fillTexelConstants(i, d, stages, c);
            if (stages.Rt[i])
                c.rtshift[i] = renderTargetShift(s, sh);
            const auto& t = s.tss[size_t(i)];
            c.bump[i][0] = bits(t[kTssBumpEnvMat00]);
            c.bump[i][1] = bits(t[kTssBumpEnvMat01]);
            c.bump[i][2] = bits(t[kTssBumpEnvMat10]);
            c.bump[i][3] = bits(t[kTssBumpEnvMat11]);
            c.bumpl[i][0] = bits(t[kTssBumpEnvLScale]);
            c.bumpl[i][1] = bits(t[kTssBumpEnvLOffset]);
        }
    }

    float D3D12Backend::targetScale() const
    {
        const Target* t = m_BoundRt ? m_BoundRt : m_BoundDs;
        if (!t || !t->gw)
            return 1;
        return float(t->w) / float(t->gw);
    }

    // the XDK's screen space offset puts the console's positions half a pixel right and down of the host's, unless a
    // program writes them without c-37; render target reads move back that far (TexUv)
    float D3D12Backend::renderTargetShift(const State& s, const DrawShaders& sh) const
    {
        bool offset = !sh.Prog || ReadsViewportOffset(s.vs->program);
        return offset ? -0.5f * targetScale() : 0.0f;
    }

    void D3D12Backend::uploadConstants(const State& s, const DrawShaders& sh, const DrawTextures& stages, GuestExtent size, DrawConstants& c)
    {
        Alloc vc = upload(sizeof(s.vsc), 256);
        std::memcpy(vc.CPU, s.vsc.data(), sizeof(s.vsc));
        Alloc dc = upload(sizeof(DrawConstants), 256);
        fillSurfaceConstants(s, size, c);
        fillFogConstants(s, c);
        fillCombinerConstants(s, c);
        fillTextureConstants(s, sh, stages, c);
        stages.Materials.bindParameters(*m_Cl.Get(), 4);
        if (sh.FixedTransform)
        {
            fillTransformConstants(s, size, c);
            fillLightConstants(s, sh.Fk, c);
        }
        std::memcpy(dc.CPU, &c, sizeof(c));
        m_Cl->SetGraphicsRootConstantBufferView(0, vc.GPU);
        m_Cl->SetGraphicsRootConstantBufferView(1, dc.GPU);
    }

    void D3D12Backend::traceDraw(const State& s, uint32_t primitive, uint32_t count, const PSOKey& k, const DrawConstants& c, const DrawTextures& stages, const Assembled& a)
    {
        blackout::TraceDraw draw{
            s.rt.data, m_BoundDs ? s.zs.data : 0, primitive, count, s.vs_handle, s.ps ? s.ps->handle : 0, k.Blend, k.Src, k.Dst, k.Zen, k.Zfunc, k.Zwrite, k.Zbias, k.Zslope, k.Cull, k.Wmask, {}, a.regs, a.vertices.data(), a.vertices.size(), s.vsc.data(), s.vsc.size(), -96, c.pc, std::size(c.pc), s.light_enable, s.lights.data(), s.lights.size()
        };
        for (int i = 0; i < 4; ++i)
        {
            TextureDesc d;
            if (!s.textures[i] || !Describe(s.textures[i], d))
                continue;
            const auto& sampler = s.tss[i];
            const auto effective = stageSampler(s, i, stages, m_RasterSampling.get());
            auto* resource = stages.Res[i];
            auto& texture = draw.Textures[i];
            texture = { true, m_Targets.contains(targetMapKey(d.data, Format(d.format).depth)), resource != nullptr,
                        d.data, d.format, d.width, d.height, stages.Sv[i].ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2D ? stages.Sv[i].Texture2D.MipLevels : d.levels,
                        sampler[kTssMinFilter], sampler[kTssMagFilter], sampler[kTssMipFilter], sampler[kTssMaxMipLevel], sampler[kTssMaxAnisotropy], bits(sampler[kTssMipLodBias]),
                        unsigned(effective.Filter), effective.MaxAnisotropy, effective.MipLODBias, effective.MinLOD, effective.MaxLOD };
            if (resource)
            {
                const auto description = resource->GetDesc();
                texture.ResourceWidth = description.Width;
                texture.ResourceHeight = description.Height;
            }
        }
        m_Trace->draw(draw);
    }

    // a stage without a texture gets a null view of its kind; the samplers read the views after
    void D3D12Backend::setTextureViewsAndSamplers(const State& s, DrawTextures& stages)
    {
        uint32_t slot = allocSRVSlots(4);
        for (int i = 0; i < 4; i++)
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.Sv[i];
            if (!stages.Res[i])
            {
                sv.ViewDimension = nullViewDimension(stages.Info[i].kind);
                sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            }
            m_Dev->CreateShaderResourceView(stages.Res[i], &sv, cpu(m_SRVHeap.Get(), slot + i, m_SRVInc));
        }
        m_Cl->SetGraphicsRootDescriptorTable(2, gpu(m_SRVHeap.Get(), slot, m_SRVInc));
        uint32_t samplers = ensureStageSamplers(s, stages);
        m_Cl->SetGraphicsRootDescriptorTable(3, gpu(m_SmpHeap.Get(), samplers, m_SmpInc));
    }

    // viewport covers the target, the guest viewport is in the shader; scissor clips to it
    void D3D12Backend::setViewportScissor(const State& s, GuestExtent guest)
    {
        float W = float(m_BoundRt ? m_BoundRt->w : m_BoundDs->w);
        float H = float(m_BoundRt ? m_BoundRt->h : m_BoundDs->h);
        D3D12_VIEWPORT vp{ 0, 0, W, H, 0, 1 };
        if (m_Jittered)
        {
            vp.TopLeftX = m_TemporalView.plan().JitterX;
            vp.TopLeftY = m_TemporalView.plan().JitterY;
        }
        m_Cl->RSSetViewports(1, &vp);
        const float sx = W / guest.W, sy = H / guest.H;
        LONG x0 = LONG(s.viewport.x * sx);
        LONG y0 = LONG(s.viewport.y * sy);
        LONG x1 = LONG((s.viewport.x + s.viewport.w) * sx);
        LONG y1 = LONG((s.viewport.y + s.viewport.h) * sy);
        if (s.scissor_count)
        {
            x0 = std::max(x0, LONG(s.scissors[0] * sx));
            y0 = std::max(y0, LONG(s.scissors[1] * sy));
            x1 = std::min(x1, LONG(s.scissors[2] * sx));
            y1 = std::min(y1, LONG(s.scissors[3] * sy));
        }
        D3D12_RECT rect{ std::clamp<LONG>(x0, 0, LONG(W)), std::clamp<LONG>(y0, 0, LONG(H)),
                         std::clamp<LONG>(x1, 0, LONG(W)), std::clamp<LONG>(y1, 0, LONG(H)) };
        m_Cl->RSSetScissorRects(1, &rect);
        m_DrawScissor = rect;
    }

    // depth tested draws at the console's frame size before the scene is finished; screen space passes do
    // not test depth, and the interface is foreground
    bool D3D12Backend::jitters(const State& s) const
    {
        return m_TemporalView.planned() && !m_Holding && s.rs[kRsZEnable] && m_BoundRt && m_BoundDs && m_BoundRt->gw == m_GuestW && m_BoundRt->gh == m_GuestH &&
               !(m_ForegroundTarget && s.rt.data == m_ForegroundTarget);
    }

    void D3D12Backend::setBlendFactorStencilRef(const State& s)
    {
        float bf[4];
        color(simpleState(s, kMBlendColor), bf);
        m_Cl->OMSetBlendFactor(bf);
        uint32_t ref = simpleState(s, kMStencilRef) & 0xFF;
        m_Cl->OMSetStencilRef(ref);
    }

    void D3D12Backend::uploadVertexBuffers(const Assembled& a)
    {
        D3D12_VERTEX_BUFFER_VIEW vbv[16];
        for (uint32_t i = 0; i < a.buffer_count; i++)
        {
            const VertexBuffer& b = a.buffers[i];
            Alloc vb = upload(b.bytes, 16);
            std::memcpy(vb.CPU, b.src, b.bytes);
            vbv[i] = { vb.GPU, b.bytes, b.stride };
        }
        m_Cl->IASetVertexBuffers(0, a.buffer_count, vbv);
    }

    void D3D12Backend::drawGeometry(const Assembled& a)
    {
        uploadVertexBuffers(a);
        m_Cl->IASetPrimitiveTopology(primitiveTopology(a));
        if (a.index_count)
        {
            uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
            Alloc ib = upload(ibytes, 4);
            std::memcpy(ib.CPU, a.index_src, ibytes);
            D3D12_INDEX_BUFFER_VIEW ibv{ ib.GPU, ibytes, a.index16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT };
            m_Cl->IASetIndexBuffer(&ibv);
        }
        issueDraw(a);
    }

    void D3D12Backend::issueDraw(const Assembled& a)
    {
        if (a.index_count)
            m_Cl->DrawIndexedInstanced(a.index_count, 1, 0, a.base_vertex, 0);
        else
            m_Cl->DrawInstanced(a.draw_count, 1, 0, 0);
    }

    void D3D12Backend::captureMotion(const State& s, const Assembled& a, const DrawShaders& sh, const PSOKey& k)
    {
        // what writes the world's depth before its motion is drawn, the weapon with it
        if (!m_Jittered || m_World.Traced || a.pretransformed || a.topology != Topology::Triangles || !k.HasRt || !k.HasDs || !k.Zen || !k.Zwrite || k.Blend)
            return;
        const uint32_t count = a.index_count ? a.index_count : a.draw_count;
        const uint32_t vertices = a.strip ? (count >= 3 ? (count - 2) * 3 : 0) : count - count % 3;
        auto* pipeline = vertices ? ensureCapturePipeline(k, sh.VsCode) : nullptr;
        if (!pipeline)
            return;
        // the shaders, the indices and the texture stay with a mesh while its vertices and constants move
        uint64_t identity = Hash(&sh.Vkey, sizeof(sh.Vkey), uint64_t(vertices));
        identity = Hash(&sh.Pkey, sizeof(sh.Pkey), identity);
        TextureDesc d;
        if (s.textures[0] && Describe(s.textures[0], d))
            identity = Hash(&d.data, sizeof(d.data), identity);
        if (a.index_count)
            identity = Hash(a.index_src, a.index_count * (a.index16 ? 2 : 4), identity);
        const ObjectMotion::Draw draw{ identity, vertices, m_DrawScissor, nearDepth(s) ? s.vsc[s_ViewportScaleRow][3] : 0.f, { s.vsc.front().data(), s.vsc.size() * s.vsc.front().size() } };
        if (!m_ObjectMotion.capture(*m_Dev.Get(), *m_Cl.Get(), draw, m_Presents))
            return;
        m_Cl->SetPipelineState(pipeline);
        issueDraw(a);
        ObjectMotion::finish(*m_Cl.Get());
    }

    // Assemble, timed and counted
    bool D3D12Backend::assembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices, Assembled& a)
    {
        auto perf_t = PerfClock::now();
        bool assembled = Assemble(s, prim, start, count, indices, a);
        FramePerf.Assemble += perfMs(perf_t);
        FramePerf.Verts += a.vertex_count;
        FramePerf.Raw += a.vertices.empty();
        return assembled;
    }

    void D3D12Backend::Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices)
    {
        if (m_Holding)
        {
            if (m_HoldOverlay)
                drawInternal(s, prim, start, count, indices);
            return;
        }
        drawInternal(s, prim, start, count, indices);
    }

    void D3D12Backend::drawInternal(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices)
    {
        PerfScope perf_draw{ FramePerf.Draw };
        FramePerf.Draws++;
        if (m_Trace)
            m_Trace->target(traceReadback(), s.rt.header ? mem::VirtualFromPhysical(s.rt.data) : 0);
        if (depthCopy(s))
            return;
        Assembled& a = m_Asm;
        if (!assembleDraw(s, prim, start, count, indices, a))
            return;
        if (!bindTargets(s))
            return;

        // vertex shader
        DrawShaders sh = classifyShaders(s, a);
        if (sh.Prog)
            ensureProgramHash(s);
        sh.Vkey = vertexKey(s, a, sh);
        ensureVertexShader(s, a, sh);

        // stage textures, then the pixel shader made for them
        DrawTextures stages;
        if (!bindStageTexturesAndTargets(s, stages))
            return;
        PixelKey pk = MakePixelKey(s, stages.Info);
        sh.NearDepth = nearDepth(s);
        const auto& materials = stages.Materials;
        sh.Pkey = materials.shaderKey(Hash(&pk, sizeof(pk))) ^ (sh.NearDepth ? s_NearDepthSalt : 0);
        ensurePixelShader(pk, sh, materials);
        if (!sh.VsCode || !sh.PsCode)
            return;

        // pipeline
        PSOKey k;
        buildPipelineKey(s, a, sh.Vh, sh.Ph, k);
        ID3D12PipelineState* pso = ensurePipeline(k, sh.VsCode, sh.PsCode);
        if (!pso)
            return;
        m_Cl->SetPipelineState(pso);

        // constants
        GuestExtent size;
        SurfaceSize(m_BoundRt ? s.rt : s.zs, size.W, size.H);
        DrawConstants c{};
        uploadConstants(s, sh, stages, size, c);

        if (m_Trace)
        {
            traceDraw(s, prim, count, k, c, stages, a);
            if (m_Trace->wantsShader(true, sh.Vkey))
            {
                const auto source = vertexHLSL(s, a, sh);
                m_Trace->shader(true, sh.Vkey, source.data(), source.size());
            }
            if (m_Trace->wantsShader(false, sh.Pkey))
            {
                const auto source = materials.shaderSource(pk);
                m_Trace->shader(false, sh.Pkey, source.data(), source.size());
            }
        }

        // texture views and samplers, viewport and scissor, blend factor and stencil reference
        m_Jittered = jitters(s);
        setTextureViewsAndSamplers(s, stages);
        setViewportScissor(s, size);
        setBlendFactorStencilRef(s);

        // geometry
        drawGeometry(a);
        captureMotion(s, a, sh, k);
        if (m_SceneEffect && m_DrawList != UINT32_MAX && !m_ForegroundTarget && m_DrawRt && m_DrawRt->gw == m_GuestW && m_DrawRt->gh == m_GuestH)
            m_ScenePending = true;
    }

} // namespace gpu::d3d12
