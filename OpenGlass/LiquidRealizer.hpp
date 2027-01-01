#pragma once
#include "framework.hpp"
#include "cpprt.hpp"
#include "Buffer2D.hpp"

namespace OpenGlass
{
	enum class LiquidKind : UINT
	{
		Window,		// a window frame, or a whole window of glass
		Taskbar,	// a floating bar inside the taskbar's own area
		Panel		// anything else that asked for a blurred background
	};

	struct CLiquidParams
	{
		D2D1_RECT_F shape{};	// the whole piece of glass on the screen, not only the part being redrawn
		float scale{ 1.f };		// 2 on a 200% screen
		float zoom{ 1.f };		// not 1 while Windows animates the window
		float hdrWhite{};		// 0 on ordinary screens
		float radius{};			// 0: what suits its kind
		LiquidKind kind{ LiquidKind::Window };
		bool dark{};
		bool active{};
		bool maximized{};
	};

	// Draws glass that bends what lies behind it. Same formula as the preview page (Liquid.hlsli).
	class CLiquidRealizer
	{
		struct Constants
		{
			float box[4];
			float edge[4];
			float tint[4];
			float look[4];
			float texel[4];
			float stride[4];
			float target[2];
			float unused[2];
		};
		static_assert(sizeof(Constants) % 16 == 0);

		winrt::com_ptr<ID3DDeviceContextState> m_contextState;
		winrt::com_ptr<ID3D11VertexShader> m_vertexShader;
		winrt::com_ptr<ID3D11PixelShader> m_small;
		winrt::com_ptr<ID3D11PixelShader> m_blur;
		winrt::com_ptr<ID3D11PixelShader> m_glass;
		winrt::com_ptr<ID3D11InputLayout> m_layout;
		winrt::com_ptr<ID3D11Buffer> m_constants;
		winrt::com_ptr<ID3D11Buffer> m_vertices;
		winrt::com_ptr<ID3D11SamplerState> m_sampler;
		winrt::com_ptr<ID3D11RasterizerState> m_rasterizer;
		winrt::com_ptr<ID3D11BlendState> m_blend;
		size_t m_vertexCapacity{};
		CBuffer2D m_sharp;
		CBuffer2D m_soft[2];
		std::vector<D2D1_POINT_2F> m_points;
		std::vector<D2D1_RECT_U> m_areas;
		bool m_initialized{};

		HRESULT Initialize(ID3D11Device* device);
		static Constants Describe(const CLiquidParams& params);
	public:
		HRESULT Render(
			ID3D11Device* device,
			ID3D11DeviceContext* context,
			ID3D11Texture2D* backBuffer,
			UINT subresource,
			ID3D11RenderTargetView* backBufferRTV,
			ID2D1Geometry* geometry,	// null when the rectangles say it all
			const D2D1_RECT_F& drawingWorldBounds,
			std::span<const D2D1_RECT_F> rectangles,
			const CLiquidParams& params
		);
		// How far from a pixel of glass the picture behind it can come from.
		static float GetReach(float scale);
	};
}
