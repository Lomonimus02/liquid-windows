#include "pch.h"
#include "resource.h"
#include "Util.hpp"
#include "Shared.hpp"
#include "BackdropCopy.hpp"
#include "LiquidRealizer.hpp"

using namespace OpenGlass;

namespace OpenGlass
{
	constexpr float c_bezel = 30.f;			// the widest curved rim, at 100%
	constexpr float c_thickness = 1.55f;	// glass under the rim, per pixel of rim
	constexpr float c_largestBend = .88f;	// LiquidBend never moves the picture further than this times the rim
	constexpr float c_colourSpread = 1.05f;
	constexpr size_t c_fewRectangles = 16;

	float BlurWidth(float scale)
	{
		return std::max(.45f, Shared::g_liquidFrost * scale * 2.6f);
	}

	class CLiquidTriangles : public winrt::implements<CLiquidTriangles, ID2D1TessellationSink, winrt::non_agile, winrt::no_weak_ref>
	{
		std::vector<D2D1_POINT_2F>& m_points;
	public:
		CLiquidTriangles(std::vector<D2D1_POINT_2F>& points) : m_points{ points } {}
		STDMETHOD_(void, AddTriangles)(_In_reads_(count) CONST D2D1_TRIANGLE* triangles, UINT32 count) override
		{
			for (const auto& triangle : std::span{ triangles, count })
			{
				m_points.insert(m_points.end(), { triangle.point1, triangle.point2, triangle.point3 });
			}
		}
		STDMETHOD(Close)() override { return S_OK; }
	};

	void AddRectangle(std::vector<D2D1_POINT_2F>& points, float left, float top, float right, float bottom)
	{
		points.insert(points.end(), { { left, top }, { right, top }, { left, bottom }, { left, bottom }, { right, top }, { right, bottom } });
	}
}

float CLiquidRealizer::GetReach(float scale)
{
	const auto bend = c_bezel * c_largestBend * c_colourSpread * scale;
	const auto blur = (BlurWidth(scale) * 3.f + 1.f) * 4.f;
	return std::ceil(bend + blur);
}

HRESULT CLiquidRealizer::Initialize(ID3D11Device* device)
{
	std::span<const UCHAR> bytes{};
	RETURN_IF_FAILED(Util::GetResDataView(bytes, IDR_RCDATA_LIQUID_VS));
	RETURN_IF_FAILED(device->CreateVertexShader(bytes.data(), bytes.size_bytes(), nullptr, m_vertexShader.put()));
	constexpr D3D11_INPUT_ELEMENT_DESC layout{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
	RETURN_IF_FAILED(device->CreateInputLayout(&layout, 1, bytes.data(), bytes.size_bytes(), m_layout.put()));
	RETURN_IF_FAILED(Util::GetResDataView(bytes, IDR_RCDATA_LIQUID_PS_SMALL));
	RETURN_IF_FAILED(device->CreatePixelShader(bytes.data(), bytes.size_bytes(), nullptr, m_small.put()));
	RETURN_IF_FAILED(Util::GetResDataView(bytes, IDR_RCDATA_LIQUID_PS_BLUR));
	RETURN_IF_FAILED(device->CreatePixelShader(bytes.data(), bytes.size_bytes(), nullptr, m_blur.put()));
	RETURN_IF_FAILED(Util::GetResDataView(bytes, IDR_RCDATA_LIQUID_PS_GLASS));
	RETURN_IF_FAILED(device->CreatePixelShader(bytes.data(), bytes.size_bytes(), nullptr, m_glass.put()));

	D3D11_BUFFER_DESC buffer{};
	buffer.ByteWidth = sizeof(Constants);
	buffer.Usage = D3D11_USAGE_DEFAULT;
	buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	RETURN_IF_FAILED(device->CreateBuffer(&buffer, nullptr, m_constants.put()));

	D3D11_SAMPLER_DESC sampler{};
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	RETURN_IF_FAILED(device->CreateSamplerState(&sampler, m_sampler.put()));

	D3D11_RASTERIZER_DESC rasterizer{};
	rasterizer.FillMode = D3D11_FILL_SOLID;
	rasterizer.CullMode = D3D11_CULL_NONE;
	rasterizer.DepthClipEnable = TRUE;
	rasterizer.ScissorEnable = TRUE;
	RETURN_IF_FAILED(device->CreateRasterizerState(&rasterizer, m_rasterizer.put()));

	D3D11_BLEND_DESC blend{};
	blend.RenderTarget[0].SrcBlend = blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	blend.RenderTarget[0].DestBlend = blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
	blend.RenderTarget[0].BlendOp = blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	RETURN_IF_FAILED(device->CreateBlendState(&blend, m_blend.put()));

	winrt::com_ptr<ID3D11Device1> device1;
	RETURN_IF_FAILED(device->QueryInterface(device1.put()));
	const auto featureLevel = device->GetFeatureLevel();
	// DWM creates its device single threaded.
	const auto flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0u;
	RETURN_IF_FAILED(device1->CreateDeviceContextState(flags, &featureLevel, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, m_contextState.put()));
	m_initialized = true;
	return S_OK;
}

CLiquidRealizer::Constants CLiquidRealizer::Describe(const CLiquidParams& params)
{
	const auto unit = std::max(params.scale * params.zoom, .05f);
	auto box = params.shape;
	float radius = 8.f * unit;
	float strength = .36f;
	float shadow = 0.f;

	switch (params.kind)
	{
	case LiquidKind::Window:
		// A plain title bar is the top of a pane that carries on behind the window, so it gets no rim underneath.
		if (const auto least = 3.f * c_bezel * unit; box.bottom - box.top < least)
		{
			box.bottom = box.top + least;
		}
		if (params.maximized)
		{
			// Its edges lie outside the screen: clear, flat glass.
			const auto out = (c_bezel + 2.f) * unit;
			box = { box.left - out, box.top - out, box.right + out, box.bottom + out };
			radius = 0.f;
		}
		break;
	case LiquidKind::Taskbar:
		// The bar floats: a gap on all sides, large round ends, as on the preview page.
		if (const auto width = box.right - box.left, height = box.bottom - box.top; width > height)
		{
			box = { box.left + 8.f * unit, box.top + 3.f * unit, box.right - 8.f * unit, box.bottom - 5.f * unit };
			radius = 15.f * unit;
			strength = .26f;
			shadow = .26f;
		}
		break;
	case LiquidKind::Panel:
		if (params.radius > 0.f)
		{
			radius = params.radius * unit;
		}
		break;
	}

	const auto halfWidth = std::max((box.right - box.left) * .5f, 1.f);
	const auto halfHeight = std::max((box.bottom - box.top) * .5f, 1.f);
	const auto bezel = std::max(std::min(c_bezel * unit, std::min(halfWidth, halfHeight) * .92f), 1.f);
	const auto frost = Shared::g_liquidFrost;
	strength *= Shared::g_liquidTint * (.55f + .9f * frost) * (params.active ? 1.f : 1.12f) * (params.dark ? 1.35f : 1.f);

	Constants constants{};
	constants.box[0] = (box.left + box.right) * .5f;
	constants.box[1] = (box.top + box.bottom) * .5f;
	constants.box[2] = halfWidth;
	constants.box[3] = halfHeight;
	constants.edge[0] = std::min({ radius, halfWidth, halfHeight });
	constants.edge[1] = unit;
	constants.edge[2] = bezel;
	constants.edge[3] = bezel * c_thickness;
	if (params.dark)
	{
		constants.tint[0] = .075f;
		constants.tint[1] = .08f;
		constants.tint[2] = .095f;
	}
	else
	{
		constants.tint[0] = constants.tint[1] = constants.tint[2] = 1.f;
	}
	constants.tint[3] = std::clamp(strength, 0.f, .95f);
	constants.look[0] = frost;
	constants.look[1] = 1.28f;
	constants.look[2] = (params.active ? 1.f : .72f) * (params.dark ? .8f : 1.f);
	constants.look[3] = params.hdrWhite;
	constants.stride[2] = BlurWidth(unit);
	constants.stride[3] = shadow;
	return constants;
}

HRESULT CLiquidRealizer::Render(
	ID3D11Device* device,
	ID3D11DeviceContext* context,
	ID3D11Texture2D* backBuffer,
	UINT subresource,
	ID3D11RenderTargetView* backBufferRTV,
	ID2D1Geometry* geometry,
	const D2D1_RECT_F& drawingWorldBounds,
	std::span<const D2D1_RECT_F> rectangles,
	const CLiquidParams& params
)
{
	BOOL protectedContent = FALSE;
	D3D11_TEXTURE2D_DESC desc{};
	RETURN_IF_FAILED(Util::GetDescAndHwProtectionStateFromTexture(backBuffer, desc, protectedContent));
	const auto mip = subresource % desc.MipLevels;
	desc.Width = std::max(1u, desc.Width >> mip);
	desc.Height = std::max(1u, desc.Height >> mip);
	const auto width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);
	const D2D1_RECT_F screen{ 0.f, 0.f, width, height };
	const auto smallWidth = (desc.Width + 3) / 4, smallHeight = (desc.Height + 3) / 4;

	if (!m_initialized)
	{
		RETURN_IF_FAILED(Initialize(device));
	}

	// What to draw: first the rectangles to prepare on the small copy, then the glass itself.
	auto bounds = drawingWorldBounds;
	if (!RectF::IntersectUnsafe(bounds, screen))
	{
		return S_OK;
	}
	const auto reach = GetReach(params.scale * std::max(params.zoom, .05f));
	m_points.clear();
	m_areas.clear();
	const auto prepare = [&](D2D1_RECT_F area)
	{
		area = { area.left - reach, area.top - reach, area.right + reach, area.bottom + reach };
		if (!RectF::IntersectUnsafe(area, screen))
		{
			return;
		}
		const D2D1_RECT_U tile
		{
			static_cast<UINT>(area.left) / 4, static_cast<UINT>(area.top) / 4,
			std::min((static_cast<UINT>(std::ceil(area.right)) + 3) / 4, smallWidth),
			std::min((static_cast<UINT>(std::ceil(area.bottom)) + 3) / 4, smallHeight)
		};
		m_areas.push_back(tile);
	};
	if (rectangles.size() <= c_fewRectangles)
	{
		for (auto rectangle : rectangles)
		{
			if (RectF::IntersectUnsafe(rectangle, bounds))
			{
				prepare(rectangle);
			}
		}
	}
	else
	{
		prepare(bounds);
	}
	if (m_areas.empty())
	{
		return S_OK;
	}
	CoalesceCopyRectangles(m_areas);
	for (const auto& area : m_areas)
	{
		AddRectangle(m_points, static_cast<float>(area.left), static_cast<float>(area.top), static_cast<float>(area.right), static_cast<float>(area.bottom));
	}
	const auto preparing = static_cast<UINT>(m_points.size());
	if (geometry)
	{
		const auto sink = winrt::make_self<CLiquidTriangles>(m_points);
		RETURN_IF_FAILED(geometry->Tessellate(nullptr, 1.f, sink.get()));
	}
	else
	{
		for (auto rectangle : rectangles)
		{
			if (RectF::IntersectUnsafe(rectangle, bounds))
			{
				AddRectangle(m_points, rectangle.left, rectangle.top, rectangle.right, rectangle.bottom);
			}
		}
	}
	const auto drawing = static_cast<UINT>(m_points.size()) - preparing;
	if (!drawing)
	{
		return S_OK;
	}

	RETURN_IF_FAILED(m_sharp.Ensure(device, desc.Width, desc.Height, desc, D3D11_BIND_SHADER_RESOURCE, protectedContent));
	RETURN_IF_FAILED(m_sharp.EnsureSRV(device));
	for (auto& buffer : m_soft)
	{
		RETURN_IF_FAILED(buffer.Ensure(device, smallWidth, smallHeight, desc, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, protectedContent));
		RETURN_IF_FAILED(buffer.EnsureRTV(device));
		RETURN_IF_FAILED(buffer.EnsureSRV(device));
	}
	if (m_points.size() > m_vertexCapacity)
	{
		const auto capacity = std::max<size_t>(std::bit_ceil(m_points.size()), 256);
		D3D11_BUFFER_DESC buffer{};
		buffer.ByteWidth = static_cast<UINT>(capacity * sizeof(D2D1_POINT_2F));
		buffer.Usage = D3D11_USAGE_DYNAMIC;
		buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		winrt::com_ptr<ID3D11Buffer> vertices;
		RETURN_IF_FAILED(device->CreateBuffer(&buffer, nullptr, vertices.put()));
		m_vertices = std::move(vertices);
		m_vertexCapacity = capacity;
	}

	winrt::com_ptr<ID3D11DeviceContext3> context3;
	RETURN_IF_FAILED(context->QueryInterface(context3.put()));
	winrt::com_ptr<ID3DDeviceContextState> previousState;
	context3->SwapDeviceContextState(m_contextState.get(), previousState.put());
	const auto restore = wil::scope_exit([&]
	{
		ID3D11ShaderResourceView* none[2]{};
		context3->PSSetShaderResources(0, 2, none);
		context3->OMSetRenderTargets(0, nullptr, nullptr);
		context3->SwapDeviceContextState(previousState.get(), nullptr);
	});
	context3->SetHardwareProtectionState(protectedContent);

	D3D11_MAPPED_SUBRESOURCE mapped{};
	RETURN_IF_FAILED(context->Map(m_vertices.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
	memcpy(mapped.pData, m_points.data(), m_points.size() * sizeof(D2D1_POINT_2F));
	context->Unmap(m_vertices.get(), 0);

	// The sharp copy. The glass reads from it while it draws over the original.
	for (const auto& area : m_areas)
	{
		const D2D1_RECT_U source{ area.left * 4, area.top * 4, std::min(area.right * 4, desc.Width), std::min(area.bottom * 4, desc.Height) };
		Util::CopyTextureRegion(context, backBuffer, m_sharp.m_texture.get(), source, source.left, source.top, subresource);
	}

	const UINT stride = sizeof(D2D1_POINT_2F), offset = 0;
	ID3D11Buffer* vertices[]{ m_vertices.get() };
	ID3D11Buffer* buffers[]{ m_constants.get() };
	ID3D11SamplerState* samplers[]{ m_sampler.get() };
	context->IASetInputLayout(m_layout.get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->IASetVertexBuffers(0, 1, vertices, &stride, &offset);
	context->VSSetShader(m_vertexShader.get(), nullptr, 0);
	context->VSSetConstantBuffers(0, 1, buffers);
	context->PSSetConstantBuffers(0, 1, buffers);
	context->PSSetSamplers(0, 1, samplers);
	context->OMSetBlendState(m_blend.get(), nullptr, 0xffffffff);
	context->RSSetState(m_rasterizer.get());

	auto constants = Describe(params);
	constants.texel[0] = 1.f / width;
	constants.texel[1] = 1.f / height;
	constants.texel[2] = .25f / static_cast<float>(smallWidth);
	constants.texel[3] = .25f / static_cast<float>(smallHeight);

	const auto pass = [&](ID3D11PixelShader* shader, ID3D11ShaderResourceView* first, ID3D11ShaderResourceView* second, ID3D11RenderTargetView* target,
		float targetWidth, float targetHeight, const D3D11_RECT& scissor, UINT count, UINT start)
	{
		ID3D11ShaderResourceView* none[2]{};
		context->PSSetShaderResources(0, 2, none);
		context->OMSetRenderTargets(1, &target, nullptr);
		ID3D11ShaderResourceView* views[]{ first, second };
		context->PSSetShaderResources(0, 2, views);
		const D3D11_VIEWPORT viewport{ 0.f, 0.f, targetWidth, targetHeight, 0.f, 1.f };
		context->RSSetViewports(1, &viewport);
		context->RSSetScissorRects(1, &scissor);
		constants.target[0] = targetWidth;
		constants.target[1] = targetHeight;
		context->UpdateSubresource(m_constants.get(), 0, nullptr, &constants, 0, 0);
		context->PSSetShader(shader, nullptr, 0);
		context->Draw(count, start);
	};

	const auto sw = static_cast<float>(smallWidth), sh = static_cast<float>(smallHeight);
	const D3D11_RECT all{ 0, 0, static_cast<LONG>(smallWidth), static_cast<LONG>(smallHeight) };
	pass(m_small.get(), m_sharp.m_srv.get(), nullptr, m_soft[0].m_rtv.get(), sw, sh, all, preparing, 0);
	constants.stride[0] = 1.f / sw;
	constants.stride[1] = 0.f;
	pass(m_blur.get(), m_soft[0].m_srv.get(), nullptr, m_soft[1].m_rtv.get(), sw, sh, all, preparing, 0);
	constants.stride[0] = 0.f;
	constants.stride[1] = 1.f / sh;
	pass(m_blur.get(), m_soft[1].m_srv.get(), nullptr, m_soft[0].m_rtv.get(), sw, sh, all, preparing, 0);

	const D3D11_RECT scissor
	{
		static_cast<LONG>(std::floor(bounds.left)), static_cast<LONG>(std::floor(bounds.top)),
		static_cast<LONG>(std::ceil(bounds.right)), static_cast<LONG>(std::ceil(bounds.bottom))
	};
	pass(m_glass.get(), m_sharp.m_srv.get(), m_soft[0].m_srv.get(), backBufferRTV, width, height, scissor, drawing, preparing);
	return S_OK;
}
