// ===== probe8 additions =====
static ID3D11VertexShader *P8VS(const char *src) {
    ID3DBlob *b = nullptr;
    if (FAILED(CompileShader(src, "main", "vs_4_0", &b))) return nullptr;
    ID3D11VertexShader *s = nullptr;
    HRESULT hr = g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s);
    if (FAILED(hr)) printf("CreateVS hr=%08lx\n", (unsigned long)hr);
    b->Release();
    return s;
}
static ID3D11PixelShader *P8PS(const char *src) {
    ID3DBlob *b = nullptr;
    if (FAILED(CompileShader(src, "main", "ps_4_0", &b))) return nullptr;
    ID3D11PixelShader *s = nullptr;
    HRESULT hr = g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s);
    if (FAILED(hr)) printf("CreatePS hr=%08lx\n", (unsigned long)hr);
    b->Release();
    return s;
}
static void P8RS(D3D11_CULL_MODE cull = D3D11_CULL_NONE, bool scissor = false, bool msaa = false, bool fccw = false) {
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = cull; rd.FrontCounterClockwise = fccw;
    rd.DepthClipEnable = TRUE; rd.ScissorEnable = scissor; rd.MultisampleEnable = msaa;
    ID3D11RasterizerState *rs = nullptr;
    g_dev->CreateRasterizerState(&rd, &rs);
    g_ctx->RSSetState(rs);
}
static void P8DSS(bool depth = false) {
    D3D11_DEPTH_STENCIL_DESC d = {};
    d.DepthEnable = depth ? TRUE : FALSE;
    d.DepthWriteMask = depth ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    d.DepthFunc = depth ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_ALWAYS;
    d.StencilEnable = FALSE;
    d.FrontFace.StencilFunc = d.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    d.FrontFace.StencilPassOp = d.FrontFace.StencilFailOp = d.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    d.BackFace = d.FrontFace;
    ID3D11DepthStencilState *s = nullptr;
    g_dev->CreateDepthStencilState(&d, &s);
    g_ctx->OMSetDepthStencilState(s, 0);
}
static void P8VP(UINT w, UINT h) {
    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
}
static ID3D11SamplerState *P8Sampler(D3D11_FILTER filter = D3D11_FILTER_MIN_MAG_MIP_POINT) {
    D3D11_SAMPLER_DESC s = {};
    s.Filter = filter;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *smp = nullptr;
    g_dev->CreateSamplerState(&s, &smp);
    return smp;
}

static int TestCube() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 dir; float z; float3 pad; };\n"
        "TextureCube tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, dir.xyz, 0);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    unsigned facePx[6][4];
    unsigned faceCol[6] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xff00ffffu, 0xffffffffu, 0xffff00ffu };
    for (int i = 0; i < 6; i++) for (int j = 0; j < 4; j++) facePx[i][j] = faceCol[i];
    D3D11_SUBRESOURCE_DATA sd[6];
    for (int i = 0; i < 6; i++) { sd[i].pSysMem = facePx[i]; sd[i].SysMemPitch = 8; sd[i].SysMemSlicePitch = 0; }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 6;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, sd, &tex);
    printf("CreateTexture2D(cube) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateSRV(cube) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    static const char *names[6] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };
    float dirs[6][4] = { {1,0,0,0}, {-1,0,0,0}, {0,1,0,0}, {0,-1,0,0}, {0,0,1,0}, {0,0,-1,0} };
    bool ok = true;
    for (int i = 0; i < 6; i++) {
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, dirs[i], 0)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb);
        g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        char nm[64]; snprintf(nm, sizeof nm, "cube.%s", names[i]);
        ok &= CheckPixel(nm, px, faceCol[i], 0);
        cb->Release();
    }
    return ok ? 0 : 1;
}

static int TestMip() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 lvl; float z; float3 pad; };\n"
        "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, uv, lvl.x);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    unsigned m0[16], m1[4], m2[1];
    for (int i = 0; i < 16; i++) m0[i] = 0xff0000ffu;
    for (int i = 0; i < 4; i++) m1[i] = 0xff00ff00u;
    m2[0] = 0xffff0000u;
    D3D11_SUBRESOURCE_DATA sd[3] = { {m0,16,0}, {m1,8,0}, {m2,4,0} };
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 4; td.Height = 4; td.MipLevels = 3; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, sd, &tex);
    printf("CreateTexture2D(mip 4x4x3) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateSRV(mip) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    unsigned exps[3] = { 0xff0000ffu, 0xff00ff00u, 0xffff0000u };
    bool ok = true;
    for (int l = 0; l < 3; l++) {
        float lv[4] = { (float)l, 0, 0, 1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, lv, 0)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        char nm[64]; snprintf(nm, sizeof nm, "mip.lod%d", l);
        ok &= CheckPixel(nm, px, exps[l], 0);
        cb->Release();
    }
    return ok ? 0 : 1;
}

static int TestGenMip() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 lvl; float z; float3 pad; };\n"
        "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard; return tex.SampleLevel(smp, uv, lvl.x); }\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    ID3D11PixelShader *psC = P8PS(kConstPS);
    if (!vs || !ps || !psC) return 1;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 4; td.Height = 4; td.MipLevels = 3; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &tex);
    printf("CreateTexture2D(genmip) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11RenderTargetView *rtv = nullptr;
    hr = g_dev->CreateRenderTargetView(tex, nullptr, &rtv);
    ID3D11ShaderResourceView *srv = nullptr;
    g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateRTV/SRV(genmip) rtv=%p srv=%p\n", (void *)rtv, (void *)srv);
    if (!rtv || !srv) return 1;
    P8VP(4, 4); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr); g_ctx->VSSetShader(vs, nullptr, 0);
    float red[4] = { 1,0,0,1 };
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, red, 0.5f)) return 1;
    g_ctx->PSSetShader(psC, nullptr, 0); g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    g_ctx->GenerateMips(srv);
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv2 = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv2)) return 1;
    P8VP(64, 64); g_ctx->OMSetRenderTargets(1, &rtv2, nullptr); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    float lv[4] = { 1,0,0,1 };
    ID3D11Buffer *cb2 = nullptr;
    if (!MakeCB(&cb2, false, lv, 0)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb2); g_ctx->Draw(3, 0);
    unsigned px = 0;
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    bool ok = CheckPixel("genmip.lod1(red)", px, 0xff0000ffu, 4);
    return ok ? 0 : 1;
}

static int TestArray() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    static const char *psSrc =
        "cbuffer CB : register(b0) { float4 sl; float z; float3 pad; };\n"
        "Texture2DArray tex : register(t0); SamplerState smp : register(s0);\n"
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  return tex.SampleLevel(smp, float3(uv.x, uv.y, sl.x), 0);\n"
        "}\n";
    ID3D11PixelShader *ps = P8PS(psSrc);
    if (!vs || !ps) return 1;
    unsigned s0[4], s1[4];
    for (int i = 0; i < 4; i++) { s0[i] = 0xff0000ffu; s1[i] = 0xff00ff00u; }
    D3D11_SUBRESOURCE_DATA sd[2] = { {s0,8,0}, {s1,8,0} };
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 2;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, sd, &tex);
    printf("CreateTexture2D(array) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11ShaderResourceView *srv = nullptr;
    hr = g_dev->CreateShaderResourceView(tex, nullptr, &srv);
    printf("CreateSRV(array) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr) || !srv) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp);
    bool ok = true;
    unsigned exps[2] = { 0xff0000ffu, 0xff00ff00u };
    for (int s = 0; s < 2; s++) {
        float sv[4] = { (float)s, 0, 0, 1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, sv, 0)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        char nm[64]; snprintf(nm, sizeof nm, "array.slice%d", s);
        ok &= CheckPixel(nm, px, exps[s], 0);
        cb->Release();
    }
    return ok ? 0 : 1;
}

static int TestSRGB() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kTexPS);
    ID3D11PixelShader *psC = P8PS(kConstPS);
    if (!vs || !ps || !psC) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 2; td.Height = 2; td.MipLevels = 1; td.ArraySize = 1;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bool ok = true;
    unsigned gray[4] = { 0xffbcbcbcu, 0xffbcbcbcu, 0xffbcbcbcu, 0xffbcbcbcu };
    D3D11_SUBRESOURCE_DATA sd = { gray, 8, 0 };
    {
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        ID3D11Texture2D *tex = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&td, &sd, &tex);
        printf("CreateTexture2D(srgb tex) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11ShaderResourceView *srv = nullptr;
        g_dev->CreateShaderResourceView(tex, nullptr, &srv);
        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
        P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        printf("srgb.sample raw=%08x\n", px);
        ok &= CheckPixel("srgb.sample(~128)", px, 0xff808080u, 6);
    }
    {
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ID3D11Texture2D *tex = nullptr;
        g_dev->CreateTexture2D(&td, &sd, &tex);
        ID3D11ShaderResourceView *srv = nullptr;
        g_dev->CreateShaderResourceView(tex, nullptr, &srv);
        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
        P8VP(64, 64); g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        printf("unorm.sample raw=%08x\n", px);
        ok &= CheckPixel("unorm.sample(188)", px, 0xffbcbcbcu, 2);
    }
    {
        D3D11_TEXTURE2D_DESC rt_td = {};
        rt_td.Width = 64; rt_td.Height = 64; rt_td.MipLevels = 1; rt_td.ArraySize = 1;
        rt_td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; rt_td.SampleDesc.Count = 1;
        rt_td.Usage = D3D11_USAGE_DEFAULT; rt_td.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D *rt = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&rt_td, nullptr, &rt);
        printf("CreateTexture2D(srgb rt) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11RenderTargetView *rtv = nullptr;
        hr = g_dev->CreateRenderTargetView(rt, nullptr, &rtv);
        if (FAILED(hr)) return 1;
        P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(psC, nullptr, 0);
        float grayf[4] = { 0.5f, 0.5f, 0.5f, 1.0f };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, grayf, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        printf("srgb.rt raw=%08x\n", px);
        ok &= CheckPixel("srgb.rt(~188)", px, 0xffbcbcbcu, 8);
    }
    return ok ? 0 : 1;
}

static int TestStencil() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    D3D11_TEXTURE2D_DESC dtd = {};
    dtd.Width = 64; dtd.Height = 64; dtd.MipLevels = 1; dtd.ArraySize = 1;
    dtd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dtd.SampleDesc.Count = 1;
    dtd.Usage = D3D11_USAGE_DEFAULT; dtd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D *ds = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&dtd, nullptr, &ds);
    printf("CreateTexture2D(stencil D24S8) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11DepthStencilView *dsv = nullptr;
    hr = g_dev->CreateDepthStencilView(ds, nullptr, &dsv);
    printf("CreateDSV(stencil) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, dsv);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    auto MakeDSS = [&](D3D11_COMPARISON_FUNC func, D3D11_STENCIL_OP passOp) -> ID3D11DepthStencilState * {
        D3D11_DEPTH_STENCIL_DESC d = {};
        d.DepthEnable = FALSE; d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; d.DepthFunc = D3D11_COMPARISON_ALWAYS;
        d.StencilEnable = TRUE; d.StencilReadMask = 0xFF; d.StencilWriteMask = 0xFF;
        d.FrontFace.StencilFunc = func; d.BackFace.StencilFunc = func;
        d.FrontFace.StencilPassOp = passOp; d.BackFace.StencilPassOp = passOp;
        d.FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP; d.BackFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
        d.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP; d.BackFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
        ID3D11DepthStencilState *s = nullptr;
        g_dev->CreateDepthStencilState(&d, &s);
        return s;
    };
    bool ok = true;
    float red[4] = { 1,0,0,1 }, green[4] = { 0,1,0,1 }, blue[4] = { 0,0,1,1 }, black[4] = { 0,0,0,1 };
    g_ctx->ClearRenderTargetView(rtv, black);
    g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    ID3D11DepthStencilState *dRep = MakeDSS(D3D11_COMPARISON_ALWAYS, D3D11_STENCIL_OP_REPLACE);
    ID3D11DepthStencilState *dEq = MakeDSS(D3D11_COMPARISON_EQUAL, D3D11_STENCIL_OP_KEEP);
    if (!dRep || !dEq) return 1;
    g_ctx->OMSetDepthStencilState(dRep, 5);
    ID3D11Buffer *cbr = nullptr;
    if (!MakeCB(&cbr, false, red, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbr); g_ctx->Draw(3, 0);
    unsigned px = 0;
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    ok &= CheckPixel("stencil.draw1(red)", px, 0xff0000ffu, 1);
    ID3D11Buffer *cbg = nullptr;
    if (!MakeCB(&cbg, false, green, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbg);
    g_ctx->OMSetDepthStencilState(dEq, 5);
    g_ctx->Draw(3, 0);
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    ok &= CheckPixel("stencil.eq5(green)", px, 0xff00ff00u, 1);
    ID3D11Buffer *cbb = nullptr;
    if (!MakeCB(&cbb, false, blue, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbb);
    g_ctx->OMSetDepthStencilState(dEq, 3);
    g_ctx->Draw(3, 0);
    if (!ReadPixel(rt, 32, 32, &px)) return 1;
    ok &= CheckPixel("stencil.eq3(stays green)", px, 0xff00ff00u, 1);
    return ok ? 0 : 1;
}

static int TestRaster() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vsFull = P8VS(kFullTriVSNoCB);
    static const char *vsTri =
        "struct O { float4 pos : SV_Position; };\n"
        "O main(uint id : SV_VertexID) {\n"
        "  float2 v[3] = { float2(-0.5,-0.5), float2(0.5,-0.5), float2(0.0,0.5) };\n"
        "  O o; o.pos = float4(v[id], 0.5, 1); return o;\n"
        "}\n";
    ID3D11VertexShader *vsT = P8VS(vsTri);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vsFull || !vsT || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    float black[4] = { 0,0,0,1 }, green[4] = { 0,1,0,1 }, red[4] = { 1,0,0,1 };
    bool ok = true;
    g_ctx->ClearRenderTargetView(rtv, black);
    P8VP(64, 64); P8RS(D3D11_CULL_NONE, true); P8DSS();
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D11_RECT rc = { 10, 10, 30, 30 };
    g_ctx->RSSetScissorRects(1, &rc);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vsFull, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, green, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
    unsigned px = 0;
    if (!ReadPixel(rt, 5, 5, &px)) return 1;
    ok &= CheckPixel("raster.scissor.out(black)", px, 0xff000000u, 1);
    if (!ReadPixel(rt, 15, 15, &px)) return 1;
    ok &= CheckPixel("raster.scissor.in(green)", px, 0xff00ff00u, 1);
    g_ctx->RSSetScissorRects(0, nullptr);
    g_ctx->VSSetShader(vsT, nullptr, 0);
    ID3D11Buffer *cbr = nullptr;
    if (!MakeCB(&cbr, false, red, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cbr);
    g_ctx->ClearRenderTargetView(rtv, black);
    P8RS(D3D11_CULL_BACK, false, false, false); g_ctx->Draw(3, 0);
    unsigned pa = 0;
    if (!ReadPixel(rt, 32, 32, &pa)) return 1;
    g_ctx->ClearRenderTargetView(rtv, black);
    P8RS(D3D11_CULL_BACK, false, false, true); g_ctx->Draw(3, 0);
    unsigned pb = 0;
    if (!ReadPixel(rt, 32, 32, &pb)) return 1;
    auto isRed = [](unsigned p) { return (p & 255) >= 250 && ((p >> 8) & 255) <= 5 && ((p >> 16) & 255) <= 5 && ((p >> 24) & 255) >= 250; };
    auto isBlack = [](unsigned p) { return (p & 255) <= 5 && ((p >> 8) & 255) <= 5 && ((p >> 16) & 255) <= 5 && ((p >> 24) & 255) >= 250; };
    bool oneRedOneBlack = (isRed(pa) && isBlack(pb)) || (isBlack(pa) && isRed(pb));
    printf("raster.cull.fccw0=%08x fccw1=%08x -> %s\n", pa, pb, oneRedOneBlack ? "PASS" : "FAIL");
    ok &= oneRedOneBlack;
    return ok ? 0 : 1;
}

static int TestBlend2() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    bool ok = true;
    {
        float bg[4] = { 0,0,1,0.5f };
        g_ctx->ClearRenderTargetView(rtv, bg);
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO; bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11BlendState *bs = nullptr;
        g_dev->CreateBlendState(&bd, &bs); g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
        float red[4] = { 1,0,0,1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, red, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("blend2.sepAlpha(alpha=dst 0.5)", px, 0x800000ffu, 2);
    }
    {
        float bg[4] = { 0,0,1,1 };
        g_ctx->ClearRenderTargetView(rtv, bg);
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO; bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
        ID3D11BlendState *bs = nullptr;
        g_dev->CreateBlendState(&bd, &bs); g_ctx->OMSetBlendState(bs, nullptr, 0xffffffff);
        float r[4] = { 1,0,0,1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, r, 0.5f)) return 1;
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("blend2.writeMaskRED", px, 0xffff00ffu, 2);
    }
    return ok ? 0 : 1;
}

static int TestShader2() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    if (!vs) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr); g_ctx->VSSetShader(vs, nullptr, 0);
    float black[4] = { 0,0,0,1 };
    bool ok = true;
    auto runFull = [&](const char *name, const char *psSrc, unsigned expect, int tol) -> bool {
        ID3D11PixelShader *ps = P8PS(psSrc);
        if (!ps) return false;
        g_ctx->ClearRenderTargetView(rtv, black);
        g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return false;
        return CheckPixel(name, px, expect, tol);
    };
    ok &= runFull("shader2.ddx>0",
        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
        "  if (pos.w < 0) discard;\n"
        "  float2 d = ddx(uv);\n"
        "  return float4(d.x > 0 ? 1 : 0, 0, 0, 1);\n"
        "}\n", 0xff0000ffu, 1);
    ok &= runFull("shader2.loop",
        "float4 main() : SV_Target {\n"
        "  float s = 0; for (int i = 0; i < 4; i++) s += i;\n"
        "  return float4(s == 6 ? 1 : 0, 0, 0, 1);\n"
        "}\n", 0xff0000ffu, 1);
    {
        ID3D11PixelShader *ps = P8PS(
            "cbuffer CB : register(b0) { float4 color; float z; float3 pad; };\n"
            "float4 main() : SV_Target { if (z > 0.25) return color; return float4(0,1,0,1); }\n");
        if (!ps) return 1;
        float red[4] = { 1,0,0,1 };
        ID3D11Buffer *cb = nullptr;
        if (!MakeCB(&cb, false, red, 0.5f)) return 1;
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("shader2.branchCb(red)", px, 0xff0000ffu, 1);
    }
    {
        ID3D11PixelShader *ps = P8PS(
            "float4 main(float4 pos : SV_Position) : SV_Target { if (pos.x < 32) discard; return float4(0,1,0,1); }\n");
        if (!ps) return 1;
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->PSSetShader(ps, nullptr, 0); g_ctx->Draw(3, 0);
        unsigned p0 = 0, p1 = 0;
        if (!ReadPixel(rt, 10, 32, &p0) || !ReadPixel(rt, 40, 32, &p1)) return 1;
        ok &= CheckPixel("shader2.discard.left(black)", p0, 0xff000000u, 1);
        ok &= CheckPixel("shader2.discard.right(green)", p1, 0xff00ff00u, 1);
    }
    {
        ID3D11PixelShader *ps = P8PS(
            "float4 main(float4 pos : SV_Position) : SV_Target { clip(pos.x - 32); return float4(1,0,0,1); }\n");
        if (!ps) return 1;
        g_ctx->ClearRenderTargetView(rtv, black); g_ctx->PSSetShader(ps, nullptr, 0); g_ctx->Draw(3, 0);
        unsigned p0 = 0, p1 = 0;
        if (!ReadPixel(rt, 10, 32, &p0) || !ReadPixel(rt, 40, 32, &p1)) return 1;
        ok &= CheckPixel("shader2.clip.left(black)", p0, 0xff000000u, 1);
        ok &= CheckPixel("shader2.clip.right(red)", p1, 0xff0000ffu, 1);
    }
    return ok ? 0 : 1;
}

static int TestInst() {
    if (!CreateDevFL10()) return 1;
    static const char *vsSrc =
        "struct O { float4 pos : SV_Position; nointerpolation float inst : TEXCOORD0; };\n"
        "O main(uint id : SV_VertexID, uint iid : SV_InstanceID) {\n"
        "  float2 p = float2((id & 1) ? 1.0 : -1.0, (id & 2) ? 1.0 : -1.0);\n"
        "  p.x = p.x * 0.5 + ((iid & 1) ? 0.5 : -0.5);\n"
        "  O o; o.pos = float4(p, 0.5, 1); o.inst = (float)iid; return o;\n"
        "}\n";
    static const char *psSrc =
        "float4 main(float4 pos : SV_Position, float inst : TEXCOORD0) : SV_Target {\n"
        "  return inst < 0.5 ? float4(1,0,0,1) : float4(0,1,0,1);\n"
        "}\n";
    ID3D11VertexShader *vs = P8VS(vsSrc);
    ID3D11PixelShader *ps = P8PS(psSrc);
    printf("CreateVS/PS(inst) vs=%p ps=%p\n", (void *)vs, (void *)ps);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    float black[4] = { 0,0,0,1 };
    g_ctx->ClearRenderTargetView(rtv, black);
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    g_ctx->DrawInstanced(4, 2, 0, 0);
    unsigned p0 = 0, p1 = 0;
    if (!ReadPixel(rt, 16, 32, &p0) || !ReadPixel(rt, 48, 32, &p1)) return 1;
    bool ok = CheckPixel("inst.0(red)", p0, 0xff0000ffu, 1) & CheckPixel("inst.1(green)", p1, 0xff00ff00u, 1);
    return ok ? 0 : 1;
}

static int TestQuery() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kConstPS);
    if (!vs || !ps) return 1;
    ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
    if (!MakeRT(64, 64, &rt, &rtv)) return 1;
    P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
    g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
    float green[4] = { 0,1,0,1 };
    ID3D11Buffer *cb = nullptr;
    if (!MakeCB(&cb, false, green, 0.5f)) return 1;
    g_ctx->PSSetConstantBuffers(0, 1, &cb);
    D3D11_QUERY_DESC qd = {}; qd.Query = D3D11_QUERY_OCCLUSION;
    ID3D11Query *q = nullptr;
    HRESULT hr = g_dev->CreateQuery(&qd, &q);
    printf("CreateQuery(occlusion) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    g_ctx->Begin(q); g_ctx->Draw(3, 0); g_ctx->End(q); g_ctx->Flush();
    UINT64 data = 0; hr = S_FALSE;
    for (int i = 0; i < 2000; i++) { hr = g_ctx->GetData(q, &data, sizeof(data), 0); if (hr != S_FALSE) break; Sleep(0); }
    printf("query.occlusion hr=%08lx data=%llu\n", (unsigned long)hr, (unsigned long long)data);
    bool ok = (hr == S_OK && data > 0);
    D3D11_QUERY_DESC qe = {}; qe.Query = D3D11_QUERY_EVENT;
    ID3D11Query *ev = nullptr;
    hr = g_dev->CreateQuery(&qe, &ev);
    printf("CreateQuery(event) hr=%08lx\n", (unsigned long)hr);
    if (SUCCEEDED(hr) && ev) {
        g_ctx->End(ev); g_ctx->Flush(); BOOL done = FALSE; hr = S_FALSE;
        for (int i = 0; i < 2000; i++) { hr = g_ctx->GetData(ev, &done, sizeof(done), 0); if (hr != S_FALSE) break; Sleep(0); }
        printf("query.event hr=%08lx done=%d\n", (unsigned long)hr, (int)done);
        ok &= (hr == S_OK && done);
    } else ok = false;
    return ok ? 0 : 1;
}

static int TestFloatRT() {
    if (!CreateDevFL10()) return 1;
    ID3D11VertexShader *vs = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *ps = P8PS(kTexPS);
    if (!vs || !ps) return 1;
    ID3D11SamplerState *smp = P8Sampler();
    bool ok = true;
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D *frt = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &frt);
        printf("CreateTexture2D(RGBA16F RT) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11RenderTargetView *frtv = nullptr;
        hr = g_dev->CreateRenderTargetView(frt, nullptr, &frtv);
        printf("CreateRTV(RGBA16F) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        float c[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
        P8VP(64, 64); P8RS(); P8DSS(); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->ClearRenderTargetView(frtv, c);
        ID3D11ShaderResourceView *srv = nullptr;
        hr = g_dev->CreateShaderResourceView(frt, nullptr, &srv);
        printf("CreateSRV(RGBA16F) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(ps, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
        unsigned px = 0;
        if (!ReadPixel(rt, 32, 32, &px)) return 1;
        ok &= CheckPixel("floatrt.rgba16f", px, 0xff4080ffu, 3);
    }
    {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_FLOAT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D *frt = nullptr;
        HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, &frt);
        printf("CreateTexture2D(R32F RT) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) ok = false;
        else {
            ID3D11RenderTargetView *frtv = nullptr;
            hr = g_dev->CreateRenderTargetView(frt, nullptr, &frtv);
            printf("CreateRTV(R32F) hr=%08lx\n", (unsigned long)hr);
            if (FAILED(hr)) ok = false;
            else {
                float c[4] = { 0.5f,0,0,0 };
                g_ctx->ClearRenderTargetView(frtv, c);
                ID3D11ShaderResourceView *srv = nullptr;
                hr = g_dev->CreateShaderResourceView(frt, nullptr, &srv);
                if (FAILED(hr)) ok = false;
                else {
                    static const char *psSrc =
                        "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
                        "float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
                        "  float v = tex.Sample(smp, uv).r;\n"
                        "  return float4(v, v, v, 1);\n"
                        "}\n";
                    ID3D11PixelShader *psr = P8PS(psSrc);
                    if (!psr) ok = false;
                    else {
                        ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
                        if (!MakeRT(64, 64, &rt, &rtv)) return 1;
                        g_ctx->OMSetRenderTargets(1, &rtv, nullptr);
                        g_ctx->VSSetShader(vs, nullptr, 0); g_ctx->PSSetShader(psr, nullptr, 0);
                        g_ctx->PSSetShaderResources(0, 1, &srv); g_ctx->PSSetSamplers(0, 1, &smp); g_ctx->Draw(3, 0);
                        unsigned px = 0;
                        if (!ReadPixel(rt, 32, 32, &px)) return 1;
                        ok &= CheckPixel("floatrt.r32f", px, 0xff808080u, 4);
                    }
                }
            }
        }
    }
    return ok ? 0 : 1;
}

static int TestSubres() {
    if (!CreateDevFL10()) return 1;
    unsigned srcPx[16]; for (int i = 0; i < 16; i++) srcPx[i] = 0xff202020u;
    srcPx[0] = 0xff0000ffu; srcPx[1] = 0xff00ff00u; srcPx[4] = 0xffff0000u; srcPx[5] = 0xffffffffu;
    unsigned dstPx[16]; for (int i = 0; i < 16; i++) dstPx[i] = 0xff101010u;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = 4; td.Height = 4; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s = { srcPx,16,0 }, d = { dstPx,16,0 };
    ID3D11Texture2D *src = nullptr, *dst = nullptr;
    HRESULT hr = g_dev->CreateTexture2D(&td, &s, &src);
    g_dev->CreateTexture2D(&td, &d, &dst);
    if (FAILED(hr)) return 1;
    D3D11_BOX box = { 1,0,0, 3,2,1 };
    g_ctx->CopySubresourceRegion(dst, 0, 0, 0, 0, src, 0, &box);
    D3D11_BOX box2 = { 0,0,0, 1,1,1 };
    g_ctx->CopySubresourceRegion(dst, 0, 2, 2, 0, src, 0, &box2);
    unsigned p00 = 0, p11 = 0, p22 = 0, p33 = 0;
    bool r = ReadPixel(dst, 0, 0, &p00) && ReadPixel(dst, 1, 1, &p11) &&
             ReadPixel(dst, 2, 2, &p22) && ReadPixel(dst, 3, 3, &p33);
    if (!r) return 1;
    bool ok = CheckPixel("subres.dst(0,0)=green", p00, 0xff00ff00u, 0) &
              CheckPixel("subres.dst(1,1)=0x20", p11, 0xff202020u, 0) &
              CheckPixel("subres.dst(2,2)=red", p22, 0xff0000ffu, 0) &
              CheckPixel("subres.dst(3,3)=0x10", p33, 0xff101010u, 0);
    return ok ? 0 : 1;
}

static int TestMSAA2() {
    if (!CreateDevFL10()) return 1;
    bool ok = true;
    UINT q1 = 99, q2 = 99, q4 = 99, q8 = 99;
    HRESULT h1 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 1, &q1);
    HRESULT h2 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 2, &q2);
    HRESULT h4 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &q4);
    HRESULT h8 = g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 8, &q8);
    printf("msaa2.quality RGBA8: 1x hr=%08lx q=%u, 2x hr=%08lx q=%u, 4x hr=%08lx q=%u, 8x hr=%08lx q=%u\n",
           (unsigned long)h1, q1, (unsigned long)h2, q2, (unsigned long)h4, q4, (unsigned long)h8, q8);
    UINT qf4 = 0, qd4 = 0, qd2 = 0;
    g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, 4, &qf4);
    g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, 4, &qd4);
    g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, 2, &qd2);
    printf("msaa2.quality RGBA16F 4x q=%u, D24S8 4x q=%u, D24S8 2x q=%u\n", qf4, qd4, qd2);
    UINT sup8 = 0, supd = 0;
    g_dev->CheckFormatSupport(DXGI_FORMAT_R8G8B8A8_UNORM, &sup8);
    g_dev->CheckFormatSupport(DXGI_FORMAT_D24_UNORM_S8_UINT, &supd);
    printf("msaa2.support RGBA8=%08x D24S8=%08x MSAA_RT=%08x MSAA_LOAD=%08x\n", sup8, supd,
           (unsigned)D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET, (unsigned)D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD);
    ok &= CheckPixel("msaa2.support.RGBA8.MSAA_RT", (sup8 & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET) ? 0xffffffffu : 0u, 0xffffffffu, 0);
    ok &= CheckPixel("msaa2.support.RGBA8.MSAA_LOAD", (sup8 & D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD) ? 0xffffffffu : 0u, 0xffffffffu, 0);
    if (!q4) { printf("msaa2: 4x not supported -> FAIL\n"); return 1; }
    ID3D11VertexShader *vsFull = P8VS(kFullTriVSNoCB);
    ID3D11PixelShader *psC = P8PS(kConstPS);
    static const char *vsEdgeSrc =
        "struct O { float4 pos : SV_Position; };\n"
        "O main(uint id : SV_VertexID) {\n"
        "  float x = -0.671875;\n"
        "  float2 p = float2((id & 1) ? x : -1.0, (id & 2) ? 1.0 : -1.0);\n"
        "  O o; o.pos = float4(p, 0.5, 1); return o;\n"
        "}\n";
    ID3D11VertexShader *vsEdge = P8VS(vsEdgeSrc);
    if (!vsFull || !psC || !vsEdge) return 1;
    auto MakeMS = [&](UINT w, UINT h, UINT count, DXGI_FORMAT fmt, UINT bindFlags, ID3D11Texture2D **tex, ID3D11RenderTargetView **rtv) -> HRESULT {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = fmt; td.SampleDesc.Count = count; td.SampleDesc.Quality = 0;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = bindFlags;
        HRESULT hr = g_dev->CreateTexture2D(&td, nullptr, tex);
        if (FAILED(hr) || !rtv) return hr;
        return g_dev->CreateRenderTargetView(*tex, nullptr, rtv);
    };
    {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 4, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        printf("msaa2.create 4x RGBA8 hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
        if (!MakeRT(64, 64, &res, &resrtv)) return 1;
        float c[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
        g_ctx->ClearRenderTargetView(msrtv, c);
        g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        unsigned px = 0;
        if (!ReadPixel(res, 32, 32, &px)) return 1;
        ok &= CheckPixel("msaa2.4x.clear+resolve", px, 0xff4080ffu, 0);
    }
    if (q2) {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        printf("msaa2.create 2x RGBA8 hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) ok = false;
        else {
            ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
            if (!MakeRT(64, 64, &res, &resrtv)) return 1;
            float c[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
            g_ctx->ClearRenderTargetView(msrtv, c);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            unsigned px = 0;
            if (!ReadPixel(res, 32, 32, &px)) return 1;
            ok &= CheckPixel("msaa2.2x.clear+resolve", px, 0xff00ff00u, 0);
        }
    }
    {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 4, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        if (FAILED(hr)) { printf("msaa2.edge create fail %08lx\n", (unsigned long)hr); ok = false; }
        else {
            ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
            if (!MakeRT(64, 64, &res, &resrtv)) return 1;
            float black[4] = { 0,0,0,1 };
            g_ctx->ClearRenderTargetView(msrtv, black);
            P8VP(64, 64); P8RS(D3D11_CULL_NONE, false, true); P8DSS();
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            g_ctx->OMSetRenderTargets(1, &msrtv, nullptr);
            g_ctx->VSSetShader(vsEdge, nullptr, 0); g_ctx->PSSetShader(psC, nullptr, 0);
            float red[4] = { 1,0,0,1 };
            ID3D11Buffer *cb = nullptr;
            if (!MakeCB(&cb, false, red, 0.5f)) return 1;
            g_ctx->PSSetConstantBuffers(0, 1, &cb); g_ctx->Draw(4, 0);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            unsigned p9 = 0, p10 = 0, p11 = 0;
            if (!ReadPixel(res, 9, 32, &p9) || !ReadPixel(res, 10, 32, &p10) || !ReadPixel(res, 11, 32, &p11)) return 1;
            printf("msaa2.edge x9=%08x x10=%08x x11=%08x\n", p9, p10, p11);
            ok &= CheckPixel("msaa2.edge.x9(full red)", p9, 0xff0000ffu, 2);
            ok &= CheckPixel("msaa2.edge.x10(~50% coverage)", p10, 0x800000ffu, 12);
            ok &= CheckPixel("msaa2.edge.x11(black)", p11, 0xff000000u, 2);
        }
    }
    {
        ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msrtv = nullptr;
        HRESULT hr = MakeMS(64, 64, 4, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, &ms, &msrtv);
        D3D11_TEXTURE2D_DESC dtd = {};
        dtd.Width = 64; dtd.Height = 64; dtd.MipLevels = 1; dtd.ArraySize = 1;
        dtd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dtd.SampleDesc.Count = 4; dtd.SampleDesc.Quality = 0;
        dtd.Usage = D3D11_USAGE_DEFAULT; dtd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        ID3D11Texture2D *ds = nullptr;
        HRESULT hd = g_dev->CreateTexture2D(&dtd, nullptr, &ds);
        printf("msaa2.create 4x D24S8 hr=%08lx\n", (unsigned long)hd);
        ID3D11DepthStencilView *dsv = nullptr;
        if (SUCCEEDED(hr) && SUCCEEDED(hd)) hd = g_dev->CreateDepthStencilView(ds, nullptr, &dsv);
        if (FAILED(hr) || FAILED(hd) || !dsv) {
            printf("msaa2.depth setup failed rtv=%08lx dsv=%08lx\n", (unsigned long)hr, (unsigned long)hd);
            ok = false;
        } else {
            ID3D11Texture2D *res = nullptr; ID3D11RenderTargetView *resrtv = nullptr;
            if (!MakeRT(64, 64, &res, &resrtv)) return 1;
            P8VP(64, 64); P8RS(D3D11_CULL_NONE, false, true);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            g_ctx->OMSetRenderTargets(1, &msrtv, dsv);
            float black[4] = { 0,0,0,1 };
            g_ctx->ClearRenderTargetView(msrtv, black);
            g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
            g_ctx->VSSetShader(vsFull, nullptr, 0); g_ctx->PSSetShader(psC, nullptr, 0);
            D3D11_DEPTH_STENCIL_DESC dd = {};
            dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS;
            dd.StencilEnable = FALSE;
            dd.FrontFace.StencilFunc = dd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
            dd.FrontFace.StencilPassOp = dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
            dd.BackFace = dd.FrontFace;
            ID3D11DepthStencilState *dss = nullptr;
            g_dev->CreateDepthStencilState(&dd, &dss);
            g_ctx->OMSetDepthStencilState(dss, 0);
            float red[4] = { 1,0,0,1 };
            ID3D11Buffer *cbr = nullptr;
            if (!MakeCB(&cbr, false, red, 0.5f)) return 1;
            g_ctx->PSSetConstantBuffers(0, 1, &cbr); g_ctx->Draw(3, 0);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            unsigned px = 0;
            if (!ReadPixel(res, 32, 32, &px)) return 1;
            ok &= CheckPixel("msaa2.depth.z0.5(red)", px, 0xff0000ffu, 1);
            float green[4] = { 0,1,0,1 };
            ID3D11Buffer *cbg = nullptr;
            if (!MakeCB(&cbg, false, green, 0.8f)) return 1;
            g_ctx->PSSetConstantBuffers(0, 1, &cbg); g_ctx->Draw(3, 0);
            g_ctx->ResolveSubresource(res, 0, ms, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            if (!ReadPixel(res, 32, 32, &px)) return 1;
            ok &= CheckPixel("msaa2.depth.z0.8 rejected(red)", px, 0xff0000ffu, 1);
        }
    }
    return ok ? 0 : 1;
}

