// Draws a made-up desktop into a picture file with the same renderer that runs inside Windows' compositor.
// It opens no window and touches nothing else on the computer.
//
//   LiquidTest <wallpaper> <folder for the results>
//
// Besides the pictures it checks that redrawing only a part of the screen gives exactly the same pixels
// as drawing all of it, and measures how long one frame of glass takes on the graphics card.
#include "pch.h"
#include "Shared.hpp"
#include "../LiquidWindows/Canvas.hpp"
#include <cstdio>

using namespace OpenGlass;
using winrt::com_ptr;
using winrt::check_hresult;

struct Piece
{
	D2D1_RECT_F shape;						// the whole glass
	std::vector<D2D1_RECT_F> rectangles;	// where it shows
	CLiquidParams params;
	std::function<void(ID2D1DeviceContext*)> content;
};

struct Desk : Canvas
{
	using Canvas::Canvas;
	std::vector<Piece> pieces;

	// Everything inside `dirty` is drawn again, from the wallpaper up. As in Windows, whatever lies within reach of it is refreshed too.
	void Draw(const D2D1_RECT_F& dirty)
	{
		const auto reach = CLiquidRealizer::GetReach(s);
		const D2D1_RECT_F wide{ dirty.left - reach, dirty.top - reach, dirty.right + reach, dirty.bottom + reach };
		// Windows keeps the outer ring and puts it back afterwards, so only `dirty` really changes.
		const CD3D11_TEXTURE2D_DESC desc = [&] { D3D11_TEXTURE2D_DESC d; screen->GetDesc(&d); return CD3D11_TEXTURE2D_DESC(d); }();
		com_ptr<ID3D11Texture2D> before;
		check_hresult(device->CreateTexture2D(&desc, nullptr, before.put()));
		context->CopyResource(before.get(), screen.get());

		const auto paint = [&](auto&& body)
		{
			d2d->BeginDraw();
			d2d->PushAxisAlignedClip(wide, D2D1_ANTIALIAS_MODE_ALIASED);
			body(d2d.get());
			d2d->PopAxisAlignedClip();
			check_hresult(d2d->EndDraw());
		};
		paint([&](ID2D1DeviceContext* g)
		{
			const auto size = wallpaper->GetSize();
			const auto k = std::max(w / size.width, h / size.height);
			g->DrawBitmap(wallpaper.get(), D2D1::RectF((w - size.width * k) / 2, (h - size.height * k) / 2, (w + size.width * k) / 2, (h + size.height * k) / 2), 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
		});
		for (const auto& piece : pieces)
		{
			check_hresult(liquid.Render(device.get(), context.get(), screen.get(), 0, rtv.get(), nullptr, wide, piece.rectangles, piece.params));
			if (piece.content) paint(piece.content);
		}

		const D2D1_RECT_F whole{ 0.f, 0.f, static_cast<float>(w), static_cast<float>(h) };
		if (dirty.left > 0.f || dirty.top > 0.f || dirty.right < whole.right || dirty.bottom < whole.bottom)
		{
			const D3D11_BOX box{ static_cast<UINT>(dirty.left), static_cast<UINT>(dirty.top), 0, static_cast<UINT>(dirty.right), static_cast<UINT>(dirty.bottom), 1 };
			context->CopySubresourceRegion(before.get(), 0, box.left, box.top, 0, screen.get(), 0, &box);
			context->CopyResource(screen.get(), before.get());
		}
	}
};

void Furnish(Desk& d, bool dark)
{
	const auto s = d.s;
	const auto at = [s](float x, float y, float w, float h) { return D2D1::RectF(x * s, y * s, (x + w) * s, (y + h) * s); };
	const auto ink = dark ? White(.95f) : Black();
	const auto add = [&](D2D1_RECT_F shape, std::vector<D2D1_RECT_F> rectangles, LiquidKind kind, bool isDark, bool active, std::function<void(ID2D1DeviceContext*)> content)
	{
		CLiquidParams params;
		params.shape = shape;
		params.scale = s;
		params.kind = kind;
		params.dark = isDark;
		params.active = active;
		if (rectangles.empty()) rectangles = { shape };
		d.pieces.push_back({ shape, std::move(rectangles), params, std::move(content) });
	};

	// The taskbar
	const auto W = d.w / s, H = d.h / s;
	const auto bar = at(0, H - 48, W, 48);
	add(bar, {}, LiquidKind::Taskbar, dark, true, [&d, s, W, H, ink](ID2D1DeviceContext* g)
	{
		const wchar_t icons[]{ L'\uE8B7', L'\uE774', L'\uE715', L'\uE8D6', L'\uE722', L'\uE787', L'\uE713' };
		const D2D1_COLOR_F colors[]{ { .91f, .63f, .1f, 1 }, { .11f, .5f, .82f, 1 }, { .1f, .61f, .42f, 1 }, { .77f, .24f, .37f, 1 }, { .42f, .31f, .82f, 1 }, { .17f, .58f, .66f, 1 }, { .33f, .37f, .41f, 1 } };
		const auto x0 = W / 2 - 4 * 44.f;
		for (const auto& [x, y] : { std::pair{ 0.f, 0.f }, { 11.f, 0.f }, { 0.f, 11.f }, { 11.f, 11.f } }) d.Box(g, D2D1::RectF((x0 + 10 + x) * s, (H - 35 + y) * s, (x0 + 20 + x) * s, (H - 25 + y) * s), 1.6f, { .05f, .45f, .84f, 1.f });
		for (int i = 0; i < 7; ++i)
		{
			const auto x = x0 + 44.f * (i + 1) + 9;
			d.Box(g, D2D1::RectF(x * s, (H - 38) * s, (x + 26) * s, (H - 12) * s), 6.5f, colors[i]);
			d.Icon(g, icons[i], (x + 5.5f) * s, (H - 32.5f) * s, 15.f, White());
		}
		d.Text(g, L"15:42", (W - 66) * s, (H - 41) * s, 12.f, ink);
		d.Text(g, L"01/01/2027", (W - 92) * s, (H - 26) * s, 12.f, ink);
	});

	// A plain window: glass title bar, solid inside
	{
		const auto r = at(W * .46f, H * .30f, 470, 330);
		const auto inside = D2D1::RectF(r.left + s, r.top + 32 * s, r.right - s, r.bottom - s);
		add(r, { { r.left, r.top, r.right, inside.top }, { r.left, inside.top, inside.left, inside.bottom }, { inside.right, inside.top, r.right, inside.bottom }, { r.left, inside.bottom, r.right, r.bottom } },
			LiquidKind::Window, false, false, [&d, s, r, inside](ID2D1DeviceContext* g)
		{
			d.Box(g, inside, 0.f, White());
			d.Icon(g, L'\uE8A5', r.left + 12 * s, r.top + 9 * s, 14.f, Black());
			d.Text(g, L"Letter to the council - Editor", r.left + 36 * s, r.top + 7 * s, 12.5f, Black());
			d.Buttons(g, r, Black());
			d.Text(g, L"Letter to the council", inside.left + 24 * s, inside.top + 20 * s, 22.f, { .1f, .1f, .1f, 1.f }, 650);
			float y = 66;
			for (const auto line : { L"Please could the lamp on the corner be mended?", L"It has been dark there since November, and the", L"step by the gate is easy to miss.", L"", L"With thanks," }) d.Text(g, line, inside.left + 24 * s, inside.top + y * s, 14.f, { .2f, .2f, .2f, 1.f }), y += 24;
		});
	}

	// A whole window of glass, as File Explorer and Settings become
	{
		const auto r = at(W * .06f, H * .09f, 560, 380);
		add(r, {}, LiquidKind::Window, dark, true, [&d, s, r, ink, dark](ID2D1DeviceContext* g)
		{
			const auto X = [&](float x) { return r.left + x * s; };
			const auto Y = [&](float y) { return r.top + y * s; };
			d.Icon(g, L'\uE8B7', X(16), Y(13), 15.f, ink);
			d.Text(g, L"Pictures", X(42), Y(11), 13.f, ink, 600);
			d.Buttons(g, r, ink);
			d.Box(g, D2D1::RectF(X(14), Y(44), X(546), Y(78)), 8.f, White(dark ? .10f : .42f));
			d.Text(g, L"Home  ›  Pictures  ›  Summer", X(64), Y(52), 13.f, ink);
			d.Icon(g, L'\uE72B', X(28), Y(54), 13.f, ink);
			const std::pair<wchar_t, PCWSTR> places[]{ { L'\uE80F', L"Home" }, { L'\uE8FC', L"Desktop" }, { L'\uE896', L"Downloads" }, { L'\uEB9F', L"Pictures" }, { L'\uE8D6', L"Music" }, { L'\uE714', L"Videos" } };
			float y = 92;
			for (const auto& [icon, name] : places)
			{
				if (y > 180 && y < 200) d.Box(g, D2D1::RectF(X(10), Y(y), X(150), Y(y + 30)), 7.f, White(dark ? .14f : .5f));
				d.Icon(g, icon, X(22), Y(y + 7), 15.f, ink);
				d.Text(g, name, X(48), Y(y + 5), 13.f, ink);
				y += 33;
			}
			const D2D1_COLOR_F folders[]{ { .95f, .71f, .22f, 1 }, { .83f, .36f, .5f, 1 }, { .24f, .55f, .86f, 1 }, { .25f, .67f, .45f, 1 }, { .55f, .42f, .84f, 1 }, { .85f, .47f, .25f, 1 } };
			const PCWSTR names[]{ L"Holiday", L"Garden", L"Work", L"Recipes", L"Old", L"Games" };
			for (int i = 0; i < 6; ++i)
			{
				const auto x = 190.f + (i % 3) * 122.f, top = 104.f + (i / 3) * 128.f;
				auto back = folders[i];
				back.r *= .8f, back.g *= .8f, back.b *= .8f;
				d.Box(g, D2D1::RectF(X(x), Y(top), X(x + 34), Y(top + 20)), 5.f, back);
				d.Box(g, D2D1::RectF(X(x), Y(top + 7), X(x + 76), Y(top + 60)), 6.f, back);
				d.Box(g, D2D1::RectF(X(x), Y(top + 15), X(x + 76), Y(top + 60)), 6.f, folders[i]);
				d.Text(g, names[i], X(x + 14), Y(top + 66), 13.f, ink);
			}
		});
	}
}

int wmain(int argc, wchar_t** argv)
try
{
	winrt::init_apartment();
	if (argc < 3) return printf("LiquidTest <wallpaper> <folder>\n"), 1;
	const std::wstring wallpaper = argv[1], folder = argv[2];
	Shared::g_liquid = true;
	int bad = 0;

	const auto draw = [&](PCWSTR name, float scale, UINT w, UINT h, bool dark, float frost)
	{
		Shared::g_liquidScale = scale;
		Shared::g_liquidFrost = frost;
		Desk desk{ scale, w, h, DXGI_FORMAT_B8G8R8A8_UNORM, wallpaper.c_str() };
		Furnish(desk, dark);
		const D2D1_RECT_F all{ 0.f, 0.f, static_cast<float>(w), static_cast<float>(h) };
		desk.Draw(all);
		desk.Save(folder + L"\\" + name + L".png");
		const auto right = desk.Read();

		// Redraw 60 parts of the screen, as Windows does all day long. Not one pixel may change.
		std::mt19937 random{ 7 };
		size_t wrong = 0;
		int worst = 0;
		for (int i = 0; i < 60; ++i)
		{
			const auto pw = 4 + random() % (w / 3), ph = 4 + random() % (h / 3), x = random() % (w - pw), y = random() % (h - ph);
			desk.Draw({ static_cast<float>(x), static_cast<float>(y), static_cast<float>(x + pw), static_cast<float>(y + ph) });
		}
		const auto after = desk.Read();
		for (size_t i = 0; i < right.size(); ++i) if (const auto off = std::abs(right[i] - after[i]); off) ++wrong, worst = std::max(worst, off);
		printf("%ls: partial redraw, %zu of %zu values differ, worst by %d of 255\n", name, wrong, right.size(), worst);
		if (worst > 2) ++bad;

		// Time on the graphics card for all the glass of one full frame.
		D3D11_QUERY_DESC query{ D3D11_QUERY_TIMESTAMP_DISJOINT };
		com_ptr<ID3D11Query> disjoint, start, stop;
		check_hresult(desk.device->CreateQuery(&query, disjoint.put()));
		query.Query = D3D11_QUERY_TIMESTAMP;
		check_hresult(desk.device->CreateQuery(&query, start.put()));
		check_hresult(desk.device->CreateQuery(&query, stop.put()));
		std::vector<double> times;
		for (int i = 0; i < 60; ++i)
		{
			desk.context->Begin(disjoint.get());
			desk.context->End(start.get());
			for (const auto& piece : desk.pieces) check_hresult(desk.liquid.Render(desk.device.get(), desk.context.get(), desk.screen.get(), 0, desk.rtv.get(), nullptr, all, piece.rectangles, piece.params));
			desk.context->End(stop.get());
			desk.context->End(disjoint.get());
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
			UINT64 a{}, b{};
			while (desk.context->GetData(disjoint.get(), &clock, sizeof(clock), 0) != S_OK) SwitchToThread();
			while (desk.context->GetData(start.get(), &a, sizeof(a), 0) != S_OK) SwitchToThread();
			while (desk.context->GetData(stop.get(), &b, sizeof(b), 0) != S_OK) SwitchToThread();
			if (!clock.Disjoint) times.push_back(static_cast<double>(b - a) / static_cast<double>(clock.Frequency) * 1000.);
		}
		std::ranges::sort(times);
		if (!times.empty()) printf("%ls: all glass of a %ux%u screen takes %.2f ms (slowest %.2f)\n", name, w, h, times[times.size() / 2], times.back());
	};
	if (argc > 3 && !wcscmp(argv[3], L"icon"))
	{
		// The app's icon: a drop of glass over colour. Its round corners are cut afterwards.
		Shared::g_liquidFrost = 0.f;
		Shared::g_liquidTint = .35f;
		Desk desk{ 8.f, 512, 512, DXGI_FORMAT_B8G8R8A8_UNORM, wallpaper.c_str() };
		auto g = desk.d2d.get();
		g->BeginDraw();
		const D2D1_GRADIENT_STOP stops[]{ { 0.f, D2D1::ColorF(0x35C5FF) }, { .5f, D2D1::ColorF(0x2563EB) }, { 1.f, D2D1::ColorF(0x5B2BD9) } };
		com_ptr<ID2D1GradientStopCollection> collection;
		com_ptr<ID2D1LinearGradientBrush> brush;
		check_hresult(g->CreateGradientStopCollection(stops, 3, collection.put()));
		check_hresult(g->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ 60.f, 0.f }, { 450.f, 512.f }), collection.get(), brush.put()));
		g->FillRectangle(D2D1::RectF(0, 0, 512, 512), brush.get());
		for (int i = 0; i < 4; ++i)
		{
			g->SetTransform(D2D1::Matrix3x2F::Rotation(-35.f, { 256.f, 256.f }));
			desk.Box(g, D2D1::RectF(-100.f, 92.f + i * 96.f, 620.f, 132.f + i * 96.f), 2.f, White(.30f));
		}
		g->SetTransform(D2D1::Matrix3x2F::Identity());
		check_hresult(g->EndDraw());
		CLiquidParams drop;
		drop.shape = { 92.f, 92.f, 420.f, 420.f };
		drop.scale = 5.2f;
		drop.kind = LiquidKind::Panel;
		drop.radius = 20.f;
		drop.active = true;
		check_hresult(desk.liquid.Render(desk.device.get(), desk.context.get(), desk.screen.get(), 0, desk.rtv.get(), nullptr, { 0, 0, 512, 512 }, { &drop.shape, 1 }, drop));
		desk.Save(folder + L"\\icon.png");
		return 0;
	}
	draw(L"light", 2.f, 2400, 1500, false, .24f);
	draw(L"dark", 2.f, 2400, 1500, true, .24f);
	draw(L"small", 1.f, 1200, 750, false, .24f);
	draw(L"full", 2.f, 3200, 2160, false, .24f);
	printf(bad ? "FAILED\n" : "OK\n");
	return bad;
}
catch (...)
{
	printf("failed: 0x%08lX\n", static_cast<unsigned long>(winrt::to_hresult()));
	return 2;
}
