#pragma once
// A picture in graphics memory with text, icons and boxes on it, for everything outside the compositor:
// the app's own window and the drawing test.
#include "LiquidRealizer.hpp"

namespace OpenGlass
{
	struct Canvas
	{
		float s;
		UINT w, h;
		winrt::com_ptr<ID3D11Device> device;
		winrt::com_ptr<ID3D11DeviceContext> context;
		winrt::com_ptr<ID3D11Texture2D> screen;
		winrt::com_ptr<ID3D11RenderTargetView> rtv;
		winrt::com_ptr<ID2D1DeviceContext> d2d;
		winrt::com_ptr<ID2D1Bitmap1> target, wallpaper;
		winrt::com_ptr<IDWriteFactory> write;
		winrt::com_ptr<IWICImagingFactory> wic;
		CLiquidRealizer liquid;

		Canvas(float scale, UINT width, UINT height, DXGI_FORMAT format, PCWSTR wallpaperPath) : s{ scale }, w{ width }, h{ height }
		{
			const D3D_FEATURE_LEVEL levels[]{ D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
			const auto create = [&](D3D_DRIVER_TYPE type) { return D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, device.put(), nullptr, context.put()); };
			// Without a graphics card the processor draws instead.
			if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE))) winrt::check_hresult(create(D3D_DRIVER_TYPE_WARP));
			const CD3D11_TEXTURE2D_DESC desc(format, w, h, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
			winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, screen.put()));
			winrt::check_hresult(device->CreateRenderTargetView(screen.get(), nullptr, rtv.put()));
			winrt::com_ptr<ID2D1Factory1> factory;
			winrt::check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, factory.put_void()));
			winrt::com_ptr<ID2D1Device> d2dDevice;
			winrt::check_hresult(factory->CreateDevice(device.as<IDXGIDevice>().get(), d2dDevice.put()));
			winrt::check_hresult(d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, d2d.put()));
			const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, D2D1::PixelFormat(format, D2D1_ALPHA_MODE_PREMULTIPLIED));
			winrt::check_hresult(d2d->CreateBitmapFromDxgiSurface(screen.as<IDXGISurface>().get(), &properties, target.put()));
			d2d->SetTarget(target.get());
			winrt::check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write.put())));
			wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
			LoadPicture(wallpaperPath);
		}

		// Leaves `wallpaper` empty if there is no such picture.
		void LoadPicture(PCWSTR path)
		{
			wallpaper = nullptr;
			winrt::com_ptr<IWICBitmapDecoder> decoder;
			if (FAILED(wic->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.put()))) return;
			winrt::com_ptr<IWICBitmapFrameDecode> frame;
			winrt::check_hresult(decoder->GetFrame(0, frame.put()));
			winrt::com_ptr<IWICFormatConverter> converter;
			winrt::check_hresult(wic->CreateFormatConverter(converter.put()));
			winrt::check_hresult(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
			winrt::check_hresult(d2d->CreateBitmapFromWicBitmap(converter.get(), nullptr, wallpaper.put()));
		}

		void Text(ID2D1DeviceContext* g, std::wstring_view text, float x, float y, float size, D2D1_COLOR_F color, int weight = 400, PCWSTR font = L"Segoe UI Variable Text")
		{
			winrt::com_ptr<IDWriteTextFormat> format;
			winrt::check_hresult(write->CreateTextFormat(font, nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight), DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size * s, L"en-gb", format.put()));
			format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
			winrt::com_ptr<ID2D1SolidColorBrush> brush;
			winrt::check_hresult(g->CreateSolidColorBrush(color, brush.put()));
			g->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
			g->DrawText(text.data(), static_cast<UINT32>(text.size()), format.get(), D2D1::RectF(x, y, x + 2000.f, y + 200.f), brush.get());
		}
		void Icon(ID2D1DeviceContext* g, wchar_t icon, float x, float y, float size, D2D1_COLOR_F color) { Text(g, { &icon, 1 }, x, y, size, color, 400, L"Segoe Fluent Icons"); }
		void Box(ID2D1DeviceContext* g, D2D1_RECT_F r, float radius, D2D1_COLOR_F color)
		{
			winrt::com_ptr<ID2D1SolidColorBrush> brush;
			winrt::check_hresult(g->CreateSolidColorBrush(color, brush.put()));
			g->FillRoundedRectangle(D2D1::RoundedRect(r, radius * s, radius * s), brush.get());
		}
		void Buttons(ID2D1DeviceContext* g, const D2D1_RECT_F& r, D2D1_COLOR_F color)
		{
			for (const auto& [icon, back] : { std::pair{ L'\uE921', 128.f }, { L'\uE922', 82.f }, { L'\uE8BB', 36.f } }) Icon(g, icon, r.right - back * s, r.top + 11.f * s, 10.f, color);
		}

		std::vector<BYTE> Read()
		{
			D3D11_TEXTURE2D_DESC desc;
			screen->GetDesc(&desc);
			desc.Usage = D3D11_USAGE_STAGING;
			desc.BindFlags = 0;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			winrt::com_ptr<ID3D11Texture2D> copy;
			winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, copy.put()));
			context->CopyResource(copy.get(), screen.get());
			D3D11_MAPPED_SUBRESOURCE mapped;
			winrt::check_hresult(context->Map(copy.get(), 0, D3D11_MAP_READ, 0, &mapped));
			const size_t row = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? w * 8ull : w * 4ull;
			std::vector<BYTE> pixels(row * h);
			for (UINT y = 0; y < h; ++y) memcpy(&pixels[row * y], static_cast<BYTE*>(mapped.pData) + static_cast<size_t>(mapped.RowPitch) * y, row);
			context->Unmap(copy.get(), 0);
			return pixels;
		}
		void Save(const std::wstring& path)
		{
			auto pixels = Read();
			winrt::com_ptr<IWICStream> stream;
			winrt::check_hresult(wic->CreateStream(stream.put()));
			winrt::check_hresult(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
			winrt::com_ptr<IWICBitmapEncoder> encoder;
			winrt::check_hresult(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put()));
			winrt::check_hresult(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
			winrt::com_ptr<IWICBitmapFrameEncode> frame;
			winrt::check_hresult(encoder->CreateNewFrame(frame.put(), nullptr));
			winrt::check_hresult(frame->Initialize(nullptr));
			winrt::check_hresult(frame->SetSize(w, h));
			auto format = GUID_WICPixelFormat32bppBGR;
			winrt::check_hresult(frame->SetPixelFormat(&format));
			if (format == GUID_WICPixelFormat24bppBGR)
			{
				for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) memmove(&pixels[i * 3], &pixels[i * 4], 3);
				winrt::check_hresult(frame->WritePixels(h, w * 3, w * 3 * h, pixels.data()));
			}
			else winrt::check_hresult(frame->WritePixels(h, w * 4, w * 4 * h, pixels.data()));
			winrt::check_hresult(frame->Commit());
			winrt::check_hresult(encoder->Commit());
		}
	};

	inline D2D1_COLOR_F White(float a = 1.f) { return { 1.f, 1.f, 1.f, a }; }
	inline D2D1_COLOR_F Black(float a = 1.f) { return { .04f, .07f, .11f, a }; }
}
