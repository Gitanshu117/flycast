/*
	Copyright 2019 flyinghead

	This file is part of reicast.

    reicast is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    reicast is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with reicast.  If not, see <https://www.gnu.org/licenses/>.
 */
#if defined(__ANDROID__) || defined(TARGET_IPHONE)

#include "vgamepad.h"
#include "gui.h"
#include "stdclass.h"
#include "imgui.h"
#include "rend/osd.h"
#include "imgui_driver.h"
#include "input/gamepad.h"
#include "input/gamepad_device.h"
#include "oslib/storage.h"
#include "oslib/resources.h"
#include "oslib/i18n.h"
#include "cfg/cfg.h"
#include "input/gamepad.h"
#include "input/mouse.h"
#include "hw/naomi/naomi_cart.h"
#include "hw/naomi/card_reader.h"
#include "hw/maple/maple_devs.h"
#include "stbi.h"
#include <atomic>
#include <cmath>

namespace vgamepad
{
static void stopEditing(bool canceled);
static void loadLayout();

struct Control
{
	Control() = default;
	Control(float x, float y, float w = 64.f, float h = 64.f)
		: pos(x, y), size(w, h), uv0(0, 0), uv1(1, 1) {}

	ImVec2 pos;
	ImVec2 size;
	ImVec2 uv0;
	ImVec2 uv1;
	bool disabled = false;
};
static Control Controls[_Count];
static bool Visible = true;
static bool serviceMode;
static bool MacrosOn;
static bool FacingRight = true;
static std::atomic<int> ActiveMacro { -1 };
static float AlphaTrans = 1.f;
static ImVec2 StickPos;	// analog stick position [-1, 1]
constexpr char const *BTN_PATH = "picture/buttons.png";
constexpr char const *BTN_PATH_ARCADE = "picture/buttons-arcade.png";
constexpr char const *CFG_SECTION = "vgamepad";

void displayCommands()
{
	draw();
    centerNextWindow();

    ImGui::Begin("##vgamepad", nullptr, ImGuiWindowFlags_NoDecoration);

	if (ImGui::Button(i18n::T("Save"), ScaledVec2(150, 50)))
	{
		stopEditing(false);
		gui_setState(GuiState::Settings);
	}
	ImGui::SameLine();
	if (ImGui::Button(i18n::T("Reset"), ScaledVec2(150, 50)))
	{
		resetEditing();
		startEditing();
		gui_setState(GuiState::VJoyEdit);
	}

	ImGui::SameLine();
	if (ImGui::Button(i18n::T("Cancel"), ScaledVec2(150, 50)))
	{
		stopEditing(true);
		gui_setState(GuiState::Settings);
	}
    ImGui::End();
}

static const char *getButtonsResPath() {
	return settings.platform.isConsole() ? BTN_PATH : BTN_PATH_ARCADE;
}

static const char *getButtonsCfgName() {
	return settings.platform.isConsole() ? "image" : "image_arcade";
}

static bool loadOSDButtons(const std::string& path)
{
	if (path.empty())
		return false;
	hostfs::File *file = hostfs::storage().openFile(path, "rb");
	if (file == nullptr)
		return false;

	stbi_set_flip_vertically_on_load_thread(1);
    int width, height, n;
	u8 *image_data = stbi_load_from_file(file, &width, &height, &n, STBI_rgb_alpha);
	delete file;
	if (image_data == nullptr)
		return false;
    try {
        imguiDriver->updateTexture(getButtonsResPath(), image_data, width, height, false);
    } catch (...) {
        // vulkan can throw during resizing
    }
    free(image_data);

    return true;
}

static ImTextureID loadOSDButtons()
{
	ImTextureID id{};
	// custom image
	std::string path = config::loadStr(CFG_SECTION, getButtonsCfgName());
	if (loadOSDButtons(path))
		return id;
	if (settings.platform.isConsole())
	{
		// legacy buttons.png in data folder
		if (loadOSDButtons(get_readonly_data_path("buttons.png")))
			return id;
		// also try the home folder (android)
		if (loadOSDButtons(get_readonly_config_path("buttons.png")))
			return id;
	}
	// default in resource
	size_t size;
	std::unique_ptr<u8[]> data = resource::load(getButtonsResPath(), size);
	stbi_set_flip_vertically_on_load_thread(1);
	int width, height, n;
	u8 *image_data = stbi_load_from_memory(data.get(), (int)size, &width, &height, &n, STBI_rgb_alpha);
    if (image_data != nullptr)
    {
        try {
            id = imguiDriver->updateTexture(getButtonsResPath(), image_data, width, height, false);
        } catch (...) {
            // vulkan can throw during resizing
        }
        free(image_data);
    }
    return id;
}

ImTextureID ImguiVGamepadTexture::getId()
{
	ImTextureID id = imguiDriver->getTexture(getButtonsResPath());
	if (id == ImTextureID())
		id = loadOSDButtons();

	return id;
}

constexpr float vjoy_tex[_Count][4] = {
	// L
	{   0,   0,  64,  64 },
	// U
	{  64,   0,  64,  64 },
	// R
	{ 128,   0,  64,  64 },
	// D
	{ 192,   0,  64,  64 },
	// Y, btn3
	{ 256,   0,  64,  64 },
	// X, btn2
	{ 320,   0,  64,  64 },
	// B, btn1
	{ 384,   0,  64,  64 },
	// A, btn0
	{ 448,   0,  64,  64 },

	// Start
	{   0,  64,  64,  64 },
	// LT
	{  64,  64,  90,  64 },
	// RT
	{ 154,  64,  90,  64 },
	// Analog
	{ 244,  64, 128, 128 },
	// Stick
	{ 372,  64,  64,  64 },
	// Fast forward
	{ 436,  64,  64,  64 },

	// C, btn4
	{   0, 128,  64,  64 },
	// Z, btn5
	{  64, 128,  64,  64 },

	// service mode
	{   0, 192,  64,  64 },
	// insert card
	{  64, 192,  64,  64 },
	// Btn6 (macro button, drawn by code)
	{ 128, 192,  64,  64 },

	// Special controls
	// service
	{ 128, 128,  64,  64 },
	// coin
	{ 384, 128,  64,  64 },
	// test
	{ 448, 128,  64,  64 },
};

static ImVec2 coinUV0, coinUV1;
static ImVec2 serviceUV0, serviceUV1;
static ImVec2 testUV0, testUV1;

constexpr float OSD_TEX_W = 512.f;
constexpr float OSD_TEX_H = 256.f;

static void setUV()
{
	int i = 0;

	for (auto& control : Controls)
	{
		control.uv0.x = (vjoy_tex[i][0] + 1) / OSD_TEX_W;
		control.uv0.y = 1.f - (vjoy_tex[i][1] + 1) / OSD_TEX_H;
		control.uv1.x = (vjoy_tex[i][0] + vjoy_tex[i][2] - 1) / OSD_TEX_W;
		control.uv1.y = 1.f - (vjoy_tex[i][1] + vjoy_tex[i][3] - 1) / OSD_TEX_H;
		i++;
		if (i >= _VisibleCount)
			break;
	}
	serviceUV0.x = (vjoy_tex[i][0] + 1) / OSD_TEX_W;
	serviceUV0.y = 1.f - (vjoy_tex[i][1] + 1) / OSD_TEX_H;
	serviceUV1.x = (vjoy_tex[i][0] + vjoy_tex[i][2] - 1) / OSD_TEX_W;
	serviceUV1.y = 1.f - (vjoy_tex[i][1] + vjoy_tex[i][3] - 1) / OSD_TEX_H;
	i++;
	coinUV0.x = (vjoy_tex[i][0] + 1) / OSD_TEX_W;
	coinUV0.y = 1.f - (vjoy_tex[i][1] + 1) / OSD_TEX_H;
	coinUV1.x = (vjoy_tex[i][0] + vjoy_tex[i][2] - 1) / OSD_TEX_W;
	coinUV1.y = 1.f - (vjoy_tex[i][1] + vjoy_tex[i][3] - 1) / OSD_TEX_H;
	i++;
	testUV0.x = (vjoy_tex[i][0] + 1) / OSD_TEX_W;
	testUV0.y = 1.f - (vjoy_tex[i][1] + 1) / OSD_TEX_H;
	testUV1.x = (vjoy_tex[i][0] + vjoy_tex[i][2] - 1) / OSD_TEX_W;
	testUV1.y = 1.f - (vjoy_tex[i][1] + vjoy_tex[i][3] - 1) / OSD_TEX_H;
	i++;

}
static OnLoad _(&setUV);

void show() {
	Visible = true;
}

void hide() {
	Visible = false;
}

ControlId hitTest(float x, float y)
{
	ControlId first = None;
	int attackMask = 0;
	for (const auto& control : Controls)
	{
		if (control.disabled
				|| !(x >= control.pos.x && x < control.pos.x + control.size.x
					&& y >= control.pos.y && y < control.pos.y + control.size.y))
			continue;
		const ControlId id = static_cast<ControlId>(&control - &Controls[0]);
		if (first == None)
			first = id;
		const int bit = attackBit(id);
		if (bit >= 0)
			attackMask |= 1 << bit;
	}
	// finger on two or more overlapping attack buttons: report them as one combo control
	if (MacrosOn && first != None && attackBit(first) >= 0 && (attackMask & (attackMask - 1)) != 0)
		return static_cast<ControlId>(ComboBase + attackMask);
	return first;
}

static u32 buttonMap[_Count] {
	DC_DPAD_LEFT,
	DC_DPAD_UP,
	DC_DPAD_RIGHT,
	DC_DPAD_DOWN,
	DC_BTN_X,
	DC_BTN_Y,
	DC_BTN_B,
	DC_BTN_A,
	DC_BTN_START,
	DC_AXIS_LT,
	DC_AXIS_RT,
	0,			// not used: analog area
	0,			// not used: analog stick
	EMU_BTN_FFORWARD,
	DC_BTN_Y,	// button 4
	DC_BTN_Z,	// button 5
	EMU_BTN_SRVMODE,
	DC_BTN_INSERT_CARD,
	0,			// not used: macro button 6
	DC_DPAD_LEFT | DC_DPAD_UP,
	DC_DPAD_RIGHT | DC_DPAD_UP,
	DC_DPAD_LEFT | DC_DPAD_DOWN,
	DC_DPAD_RIGHT | DC_DPAD_DOWN,
};

void setButtonMap()
{
	const bool arcade = settings.platform.isArcade();
	if (serviceMode)
	{
		buttonMap[A] = DC_BTN_D;
		buttonMap[B] = DC_DPAD2_UP;
		buttonMap[X] = DC_DPAD2_DOWN;
	}
	else
	{
		buttonMap[A] = DC_BTN_A;
		buttonMap[B] = DC_BTN_B;
		buttonMap[X] = arcade ? DC_BTN_C : DC_BTN_X;
	}
	buttonMap[Y] = arcade ? DC_BTN_X : DC_BTN_Y;
}

u32 controlToDcKey(ControlId control)
{
	if (control >= Left && control < _Count)
		return buttonMap[control];
	else
		return 0;
}

void setAnalogStick(float x, float y) {
	StickPos.x = x;
	StickPos.y = y;
}

bool macrosEnabled() { return MacrosOn; }
bool isFacingRight() { return FacingRight; }
void toggleFacing() { FacingRight = !FacingRight; }
void setActiveMacro(int controlId) { ActiveMacro = controlId; }

float getControlWidth(ControlId control) {
	return Controls[control].size.x;	
}

void toggleServiceMode()
{
	serviceMode = !serviceMode;
	if (serviceMode)
	{
		Controls[A].disabled = false;
		Controls[B].disabled = false;
		Controls[X].disabled = false;
		setButtonMap();
	}
	else {
		startGame();
	}
}

static void drawButtonDim(ImDrawList *drawList, const Control& control, int state)
{
	if (control.disabled)
		return;
	float scale_h = settings.display.height / 480.f;
	float offs_x = (settings.display.width - scale_h * 640.f) / 2.f;
	ImVec2 pos = control.pos * scale_h;
	ImVec2 size = control.size * scale_h;
	pos.x += offs_x;
	ControlId controlId = static_cast<ControlId>(&control - &Controls[0]);
	if (controlId == AnalogStick)
		pos += StickPos * size;

	float col = (0.5f - 0.25f * state / 255) * AlphaTrans;
	float alpha = (100.f - config::VirtualGamepadTransparency) / 100.f * AlphaTrans;
	ImVec4 color(col, col, col, alpha);

	const ImVec2* uv0 = &control.uv0;
	const ImVec2* uv1 = &control.uv1;
	if (serviceMode)
		switch (controlId)
		{
		case A:
			uv0 = &coinUV0;
			uv1 = &coinUV1;
			break;
		case B:
			uv0 = &serviceUV0;
			uv1 = &serviceUV1;
			break;
		case X:
			uv0 = &testUV0;
			uv1 = &testUV1;
			break;
		default:
			break;
		}

    ImguiVGamepadTexture tex;
	tex.draw(drawList, pos, size, *uv0, *uv1, color);
}

static ImU32 rgba(float r, float g, float b, float a) {
	return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
}

static void drawOutlinedText(ImDrawList *drawList, float fontSize, ImVec2 pos, ImU32 color, float alpha, const char *text)
{
	ImFont *font = ImGui::GetFont();
	const float o = fontSize * 0.04f + 1.f;
	const ImU32 outline = rgba(0.f, 0.f, 0.f, 0.85f * alpha);
	drawList->AddText(font, fontSize, ImVec2(pos.x - o, pos.y), outline, text);
	drawList->AddText(font, fontSize, ImVec2(pos.x + o, pos.y), outline, text);
	drawList->AddText(font, fontSize, ImVec2(pos.x, pos.y - o), outline, text);
	drawList->AddText(font, fontSize, ImVec2(pos.x, pos.y + o), outline, text);
	drawList->AddText(font, fontSize, pos, color, text);
}

// Gold frame shared by every button: thick gold line plus a thin light inner line
static void drawGoldBorder(ImDrawList *drawList, const ImVec2& p0, const ImVec2& p1, float rounding, float m, float alpha, bool bright)
{
	const float th = m * 0.028f + 1.5f;
	const ImU32 gold = bright ? rgba(1.f, 0.93f, 0.62f, alpha) : rgba(0.98f, 0.78f, 0.28f, alpha);
	drawList->AddRect(p0, p1, gold, rounding, 0, th);
	const float i = th * 1.8f;
	drawList->AddRect(ImVec2(p0.x + i, p0.y + i), ImVec2(p1.x - i, p1.y - i),
			rgba(1.f, 1.f, 1.f, 0.22f * alpha), rounding * 0.8f, 0, 1.5f);
}

// Dark glass plate with gloss and gold frame (gold fill when active)
static void drawGlassPlate(ImDrawList *drawList, const ImVec2& p0, const ImVec2& p1, float rounding, bool active, float alpha)
{
	const float w = p1.x - p0.x;
	const float h = p1.y - p0.y;
	const float m = w < h ? w : h;
	const float shadow = m * 0.04f;
	const float inset = m * 0.06f;
	drawList->AddRectFilled(ImVec2(p0.x + shadow, p0.y + shadow), ImVec2(p1.x + shadow, p1.y + shadow),
			rgba(0.f, 0.f, 0.f, 0.35f * alpha), rounding);
	if (active)
		drawList->AddRectFilled(p0, p1, rgba(0.98f, 0.76f, 0.25f, 0.92f * alpha), rounding);
	else
		drawList->AddRectFilled(p0, p1, rgba(0.05f, 0.08f, 0.18f, 0.65f * alpha), rounding);
	drawList->AddRectFilled(ImVec2(p0.x + inset, p0.y + inset), ImVec2(p1.x - inset, p0.y + h * 0.45f),
			rgba(1.f, 1.f, 1.f, (active ? 0.18f : 0.07f) * alpha), rounding * 0.8f, ImDrawFlags_RoundCornersTop);
	drawGoldBorder(drawList, p0, p1, rounding, m, alpha, active);
}

// Thick stroke with a dark outline so the icon stays readable on any background
static void drawStroke(ImDrawList *drawList, const ImVec2 *pts, int count, ImU32 col, ImU32 outline, float th, float ol)
{
	drawList->AddPolyline(pts, count, outline, 0, th + ol * 2.f);
	drawList->AddPolyline(pts, count, col, 0, th);
}

// Arrow head: e is the centre of its base, t the unit direction
static void drawArrowHead(ImDrawList *drawList, const ImVec2& e, const ImVec2& t, float size, ImU32 col, ImU32 outline)
{
	const ImVec2 n(-t.y, t.x);
	const ImVec2 pts[3] = {
		ImVec2(e.x + t.x * size * 1.5f, e.y + t.y * size * 1.5f),
		ImVec2(e.x + n.x * size, e.y + n.y * size),
		ImVec2(e.x - n.x * size, e.y - n.y * size),
	};
	const ImVec2 g((pts[0].x + pts[1].x + pts[2].x) / 3.f, (pts[0].y + pts[1].y + pts[2].y) / 3.f);
	drawList->AddTriangleFilled(
			ImVec2(g.x + (pts[0].x - g.x) * 1.4f, g.y + (pts[0].y - g.y) * 1.4f),
			ImVec2(g.x + (pts[1].x - g.x) * 1.4f, g.y + (pts[1].y - g.y) * 1.4f),
			ImVec2(g.x + (pts[2].x - g.x) * 1.4f, g.y + (pts[2].y - g.y) * 1.4f), outline);
	drawList->AddTriangleFilled(pts[0], pts[1], pts[2], col);
}

// Motion icon in the style of the game's command list: a ring arc with an arrow head
// and the stick pushed down for the quarter circle, a Z with an arrow head for the dragon punch
static void drawMotionGlyph(ImDrawList *drawList, const ImVec2& c, float r, int dir, bool dragon, ImU32 col, ImU32 outline)
{
	const float d = dir >= 0 ? 1.f : -1.f;
	const float th = r * 0.10f + 1.f;
	const float ol = th * 0.35f + 1.f;
	const float head = r * 0.16f;
	if (!dragon)
	{
		const float R = r * 0.72f;
		constexpr int N = 16;
		ImVec2 pts[N + 1];
		for (int i = 0; i <= N; i++)
		{
			// from straight down, around the forward side, to about 30 degrees above horizontal
			const float a = (90.f - 120.f * (float)i / N) * 0.0174532925f;
			pts[i] = ImVec2(c.x + d * R * std::cos(a), c.y + R * std::sin(a));
		}
		// stick pushed down, with a short foot
		const ImVec2 stick[3] = {
			ImVec2(c.x, c.y - r * 0.05f), ImVec2(c.x, c.y + R), ImVec2(c.x - d * r * 0.2f, c.y + R) };
		drawStroke(drawList, stick, 3, col, outline, th, ol);
		drawStroke(drawList, pts, N + 1, col, outline, th, ol);
		float tx = pts[N].x - pts[N - 1].x;
		float ty = pts[N].y - pts[N - 1].y;
		const float len = std::sqrt(tx * tx + ty * ty);
		if (len > 0.f) {
			tx /= len;
			ty /= len;
		}
		drawArrowHead(drawList, pts[N], ImVec2(tx, ty), head, col, outline);
	}
	else
	{
		// dragon punch: top bar, diagonal, bottom bar with the arrow head
		const float h = r * 0.42f;
		const ImVec2 pts[4] = {
			ImVec2(c.x - d * h, c.y - h),
			ImVec2(c.x + d * h, c.y - h),
			ImVec2(c.x - d * h, c.y + h),
			ImVec2(c.x + d * h * 0.85f, c.y + h),
		};
		drawStroke(drawList, pts, 4, col, outline, th, ol);
		drawArrowHead(drawList, pts[3], ImVec2(d, 0.f), head, col, outline);
	}
}

// D-pad arm (dir: 0 left, 1 up, 2 right, 3 down)
static void drawDpadArm(ImDrawList *drawList, const Control& control, int dir, bool pressed)
{
	if (control.disabled)
		return;
	float scale_h = settings.display.height / 480.f;
	float offs_x = (settings.display.width - scale_h * 640.f) / 2.f;
	float px = control.pos.x * scale_h + offs_x;
	float py = control.pos.y * scale_h;
	float sx = control.size.x * scale_h;
	float sy = control.size.y * scale_h;
	const float m = sx < sy ? sx : sy;
	const float mg = m * 0.06f;
	const float alpha = (100.f - config::VirtualGamepadTransparency) / 100.f * AlphaTrans;
	drawGlassPlate(drawList, ImVec2(px + mg, py + mg), ImVec2(px + sx - mg, py + sy - mg), m * 0.22f, pressed, alpha);

	const ImVec2 c(px + sx * 0.5f, py + sy * 0.5f);
	const float t = m * 0.2f;
	const ImU32 col = pressed ? rgba(0.05f, 0.08f, 0.18f, alpha) : rgba(1.f, 0.94f, 0.75f, alpha);
	switch (dir)
	{
	case 0:
		drawList->AddTriangleFilled(ImVec2(c.x - t, c.y), ImVec2(c.x + t * 0.6f, c.y - t), ImVec2(c.x + t * 0.6f, c.y + t), col);
		break;
	case 1:
		drawList->AddTriangleFilled(ImVec2(c.x, c.y - t), ImVec2(c.x - t, c.y + t * 0.6f), ImVec2(c.x + t, c.y + t * 0.6f), col);
		break;
	case 2:
		drawList->AddTriangleFilled(ImVec2(c.x + t, c.y), ImVec2(c.x - t * 0.6f, c.y - t), ImVec2(c.x - t * 0.6f, c.y + t), col);
		break;
	default:
		drawList->AddTriangleFilled(ImVec2(c.x, c.y + t), ImVec2(c.x - t, c.y - t * 0.6f), ImVec2(c.x + t, c.y - t * 0.6f), col);
		break;
	}
}

static void drawStartButton(ImDrawList *drawList, const Control& control, bool pressed)
{
	if (control.disabled)
		return;
	float scale_h = settings.display.height / 480.f;
	float offs_x = (settings.display.width - scale_h * 640.f) / 2.f;
	float px = control.pos.x * scale_h + offs_x;
	float py = control.pos.y * scale_h;
	float sx = control.size.x * scale_h;
	float sy = control.size.y * scale_h;
	const float m = sx < sy ? sx : sy;
	const float mg = m * 0.06f;
	const float alpha = (100.f - config::VirtualGamepadTransparency) / 100.f * AlphaTrans;
	drawGlassPlate(drawList, ImVec2(px + mg, py + mg), ImVec2(px + sx - mg, py + sy - mg), m * 0.3f, pressed, alpha);

	const char *label = "START";
	const float fontSize = m * 0.26f;
	ImVec2 textSize = ImGui::GetFont()->CalcTextSizeA(fontSize, 1000000.f, 0.f, label);
	const ImU32 col = pressed ? rgba(0.05f, 0.08f, 0.18f, alpha) : rgba(1.f, 0.94f, 0.75f, alpha);
	drawOutlinedText(drawList, fontSize,
			ImVec2(px + (sx - textSize.x) * 0.5f, py + (sy - textSize.y) * 0.5f), col, alpha, label);
}

// Motion button: dark glass disc with a gold ring and a motion icon
static void drawMacroButton(ImDrawList *drawList, const Control& control, int dir, bool dragon, bool active)
{
	if (control.disabled)
		return;
	float scale_h = settings.display.height / 480.f;
	float offs_x = (settings.display.width - scale_h * 640.f) / 2.f;
	float px = control.pos.x * scale_h + offs_x;
	float py = control.pos.y * scale_h;
	float sx = control.size.x * scale_h;
	float sy = control.size.y * scale_h;
	const ImVec2 c(px + sx * 0.5f, py + sy * 0.5f);
	const float r = (sx < sy ? sx : sy) * 0.45f;
	const float alpha = (100.f - config::VirtualGamepadTransparency) / 100.f * AlphaTrans;

	// drop shadow, body, gloss, gold ring
	drawList->AddCircleFilled(ImVec2(c.x, c.y + r * 0.08f), r, rgba(0.f, 0.f, 0.f, 0.35f * alpha), 40);
	if (active)
		drawList->AddCircleFilled(c, r, rgba(0.98f, 0.76f, 0.25f, 0.92f * alpha), 40);
	else
		drawList->AddCircleFilled(c, r, rgba(0.05f, 0.08f, 0.18f, 0.65f * alpha), 40);
	drawList->AddCircleFilled(ImVec2(c.x, c.y - r * 0.4f), r * 0.55f,
			rgba(1.f, 1.f, 1.f, (active ? 0.18f : 0.07f) * alpha), 40);
	drawList->AddCircle(c, r, rgba(0.98f, 0.78f, 0.28f, alpha), 40, r * 0.09f + 1.f);

	// motion icon
	const ImU32 iconCol = active ? rgba(0.05f, 0.08f, 0.18f, alpha) : rgba(1.f, 0.96f, 0.85f, alpha);
	drawMotionGlyph(drawList, c, r, dir, dragon, iconCol, rgba(0.f, 0.f, 0.f, 0.55f * alpha));
}

// Attack button: glossy rounded plate, blue for punches and red for kicks
static void drawRectButton(ImDrawList *drawList, const Control& control, const char *label, bool kick, bool pressed)
{
	if (control.disabled)
		return;
	float scale_h = settings.display.height / 480.f;
	float offs_x = (settings.display.width - scale_h * 640.f) / 2.f;
	float px = control.pos.x * scale_h + offs_x;
	float py = control.pos.y * scale_h;
	float sx = control.size.x * scale_h;
	float sy = control.size.y * scale_h;
	const float m = sx < sy ? sx : sy;
	const float alpha = (100.f - config::VirtualGamepadTransparency) / 100.f * AlphaTrans;
	const float rounding = m * 0.18f;
	const float inset = m * 0.05f;
	const float shadow = m * 0.04f;
	const ImVec2 p0(px, py);
	const ImVec2 p1(px + sx, py + sy);

	// colour: pressed buttons get lighter and more opaque
	float r = kick ? 0.86f : 0.14f;
	float g = kick ? 0.18f : 0.42f;
	float b = kick ? 0.20f : 0.90f;
	if (pressed)
	{
		r += (1.f - r) * 0.35f;
		g += (1.f - g) * 0.35f;
		b += (1.f - b) * 0.35f;
	}

	// drop shadow, body, darker lower half, top gloss
	drawList->AddRectFilled(ImVec2(p0.x + shadow, p0.y + shadow), ImVec2(p1.x + shadow, p1.y + shadow),
			rgba(0.f, 0.f, 0.f, 0.35f * alpha), rounding);
	drawList->AddRectFilled(p0, p1, rgba(r, g, b, (pressed ? 0.92f : 0.50f) * alpha), rounding);
	drawList->AddRectFilled(ImVec2(p0.x, py + sy * 0.55f), p1, rgba(0.f, 0.f, 0.f, 0.22f * alpha),
			rounding, ImDrawFlags_RoundCornersBottom);
	drawList->AddRectFilled(ImVec2(p0.x + inset, p0.y + inset), ImVec2(p1.x - inset, py + sy * 0.45f),
			rgba(1.f, 1.f, 1.f, (pressed ? 0.10f : 0.20f) * alpha), rounding * 0.8f, ImDrawFlags_RoundCornersTop);

	// gold frame, same as the macro buttons
	drawGoldBorder(drawList, p0, p1, rounding, m, alpha, pressed);

	// label
	const float fontSize = m * 0.36f;
	ImVec2 textSize = ImGui::GetFont()->CalcTextSizeA(fontSize, 1000000.f, 0.f, label);
	drawOutlinedText(drawList, fontSize,
			ImVec2(px + (sx - textSize.x) * 0.5f, py + (sy - textSize.y) * 0.5f),
			rgba(1.f, 1.f, 1.f, alpha), alpha, label);
}

static void drawButton(ImDrawList *drawList, const Control& control, bool state) {
	drawButtonDim(drawList, control, state ? 0 : 255);
}

void draw()
{
	if (Controls[Left].pos.x == 0.f)
	{
		loadLayout();
		if (Controls[Left].pos.x == 0.f)
			// mark done
			Controls[Left].pos.x = 1e-12f;
	}
		
	ImDrawList *drawList = ImGui::GetBackgroundDrawList();
	if (MacrosOn)
	{
		drawDpadArm(drawList, Controls[Left], 0, (kcode[0] & buttonMap[Left]) == 0);
		drawDpadArm(drawList, Controls[Up], 1, (kcode[0] & buttonMap[Up]) == 0);
		drawDpadArm(drawList, Controls[Right], 2, (kcode[0] & buttonMap[Right]) == 0);
		drawDpadArm(drawList, Controls[Down], 3, (kcode[0] & buttonMap[Down]) == 0);
	}
	else
	{
		drawButton(drawList, Controls[Left], kcode[0] & buttonMap[Left]);
		drawButton(drawList, Controls[Up], kcode[0] & buttonMap[Up]);
		drawButton(drawList, Controls[Right], kcode[0] & buttonMap[Right]);
		drawButton(drawList, Controls[Down], kcode[0] & buttonMap[Down]);
	}

	if (MacrosOn)
	{
		drawRectButton(drawList, Controls[X], "LP", false, (kcode[0] & buttonMap[X]) == 0);
		drawRectButton(drawList, Controls[Y], "MP", false, (kcode[0] & buttonMap[Y]) == 0);
		drawRectButton(drawList, Controls[B], "MK", true, (kcode[0] & buttonMap[B]) == 0);
		drawRectButton(drawList, Controls[A], "LK", true, (kcode[0] & buttonMap[A]) == 0);
	}
	else
	{
		drawButton(drawList, Controls[X], kcode[0] & buttonMap[X]);
		drawButton(drawList, Controls[Y], kcode[0] & buttonMap[Y]);
		drawButton(drawList, Controls[B], kcode[0] & buttonMap[B]);
		drawButton(drawList, Controls[A], kcode[0] & buttonMap[A]);
	}

	if (MacrosOn)
		drawStartButton(drawList, Controls[Start], (kcode[0] & buttonMap[Start]) == 0);
	else
		drawButton(drawList, Controls[Start], kcode[0] & buttonMap[Start]);

	if (MacrosOn)
	{
		drawRectButton(drawList, Controls[LeftTrigger], "HP", false, (lt[0] >> 8) > 127);
		drawRectButton(drawList, Controls[RightTrigger], "HK", true, (rt[0] >> 8) > 127);
	}
	else
	{
		drawButtonDim(drawList, Controls[LeftTrigger], lt[0] >> 8);

		drawButtonDim(drawList, Controls[RightTrigger], rt[0] >> 8);
	}

	drawButton(drawList, Controls[AnalogArea], true);
	drawButton(drawList, Controls[AnalogStick], false);

	if (MacrosOn)
	{
		const int active = ActiveMacro;
		drawMacroButton(drawList, Controls[Btn5], -1, false, active == Btn5);
		drawMacroButton(drawList, Controls[Btn4], 1, false, active == Btn4);
		drawMacroButton(drawList, Controls[Btn6], -1, true, active == Btn6);
		drawMacroButton(drawList, Controls[FastForward], 1, true, active == FastForward);
	}
	else
	{
		drawButton(drawList, Controls[FastForward], false);
		drawButton(drawList, Controls[Btn4], kcode[0] & buttonMap[Btn4]);
		drawButton(drawList, Controls[Btn5], kcode[0] & buttonMap[Btn5]);
		drawButton(drawList, Controls[ServiceMode], !serviceMode);
		drawButton(drawList, Controls[InsertCard], kcode[0] & buttonMap[InsertCard]);
	}

	AlphaTrans += ((float)Visible - AlphaTrans) / 2;
}

static float getUIScale() {
	// scale is 1.1 for a 320 dpi screen of height 750
	return 1.1f * 750.f / settings.display.height * settings.display.dpi / 320.f;
}

struct LayoutElement
{
	const std::string name;
	const float dx, dy;	// default pos in dc coords, relative to sides (or middle if 0)
	const float dw, dh;	// default size in dc coords

	float x, y;			// normalized coordinates [0, 1]
	float w, h;			// normalized coordinates [0, 1], scaled with uiScale
	float scale;		// user scale

	void load()
	{
		x = config::loadFloat(CFG_SECTION, name + "_x", x);
		y = config::loadFloat(CFG_SECTION, name + "_y", y);
		scale = config::loadFloat(CFG_SECTION, name + "_scale", scale);
	}
	void save() const
	{
		config::saveFloat(CFG_SECTION, name + "_x", x);
		config::saveFloat(CFG_SECTION, name + "_y", y);
		config::saveFloat(CFG_SECTION, name + "_scale", scale);
	}

	bool hitTest(float nx, float ny) const {
		return nx >= x && nx < x + w * scale
			&& ny >= y && ny < y + h * scale;
	}

	void applyUiScale()
	{
		const float dcw = 480.f * (float)settings.display.width / settings.display.height;
		const float uiscale = getUIScale();
		w = dw / dcw * uiscale;
		h = dh / 480.f * uiscale;
	}

	void reset()
	{
		applyUiScale();
		scale = 1.f;
		const float dcw = 480.f * (float)settings.display.width / settings.display.height;
		const float uiscale = getUIScale();
		if (dx == 0)
			x = 0.5f - w / 2;
		else if (dx > 0)
			x = dx / dcw * uiscale;
		else
			x = 1.f - w + dx / dcw * uiscale;
		if (dy == 0)
			y = 0.5f - h / 2;
		else if (dy > 0)
			y = dy / 480.f * uiscale;
		else
			y = 1.f - h + dy / 480.f * uiscale;
	}
};
static LayoutElement Layout[] {
	{ "dpad",      32.f, -24.f, 192.f, 192.f },
	{ "buttons",  -24.f, -24.f, 192.f, 192.f },
	{ "start",      0.f, -24.f,  64.f,  64.f },
	{ "LT",        -8.f,-236.f, 125.f,  88.f },		// HP
	{ "RT",       -97.f,-236.f, 125.f,  88.f },		// HK
	{ "analog",    40.f,-320.f, 128.f, 128.f },
	{ "fforward", 152.f, -48.f,  64.f,  64.f },		// DP right

	{ "btn4",     156.f, 100.f,  64.f,  64.f },		// QC right
	{ "btn5",      24.f, 100.f,  64.f,  64.f },		// QC left
	{ "service",  -24.f,  96.f,  64.f,  64.f },
	{ "inscard",   40.f,-250.f,  64.f,  64.f },
	{ "btn6",      24.f, -47.f,  64.f,  64.f },		// DP left
	{ "atkX",      -6.f, -86.f, 125.f,  88.f },		// LP
	{ "atkY",      -9.f,-144.f, 125.f,  88.f },		// MP
	{ "atkB",     -97.f,-144.f, 125.f,  88.f },		// MK
	{ "atkA",     -97.f, -86.f, 125.f,  88.f },		// LK
};

static void applyLayout()
{
	const float dcw = 480.f * (float)settings.display.width / settings.display.height;
	const float dx = (dcw - 640.f) / 2;
	const float uiscale = getUIScale();
	float x, y, scale;

	// DPad
	x = Layout[Elem_DPad].x * dcw - dx;
	y = Layout[Elem_DPad].y * 480.f;
	scale = Layout[Elem_DPad].scale * uiscale;
	Controls[Left].pos =   { x + 0.f * scale, y + 64.f * scale };
	Controls[Up].pos =     { x + 64.f * scale, y + 0.f * scale };
	Controls[Right].pos =  { x + 128.f * scale, y + 64.f * scale };
	Controls[Down].pos =   { x + 64.f * scale, y + 128.f * scale };
	for (int control = Left; control <= Down; control++)
		Controls[control].size = { 64.f * scale, 64.f * scale };

	Controls[LeftUp].pos =     { x + 0.f * scale, y + 0.f * scale };
	Controls[LeftDown].pos =   { x + 0.f * scale, y + 128.f * scale };
	Controls[RightUp].pos =    { x + 128.f * scale, y + 0.f * scale };
	Controls[RightDown].pos =  { x + 128.f * scale, y + 128.f * scale };
	for (int control = LeftUp; control <= RightDown; control++)
		Controls[control].size = { 64.f * scale, 64.f * scale };

	// Buttons
	if (MacrosOn)
	{
		// four separate rectangular attack buttons (LT and RT are separate elements already)
		const ControlId atkIds[4] = { X, Y, B, A };
		const Element atkElems[4] = { Elem_AtkX, Elem_AtkY, Elem_AtkB, Elem_AtkA };
		for (int i = 0; i < 4; i++)
		{
			const LayoutElement& e = Layout[atkElems[i]];
			scale = e.scale * uiscale;
			Controls[atkIds[i]].pos =  { e.x * dcw - dx, e.y * 480.f };
			Controls[atkIds[i]].size = { e.dw * scale, e.dh * scale };
		}
	}
	else
	{
		x = Layout[Elem_Buttons].x * dcw - dx;
		y = Layout[Elem_Buttons].y * 480.f;
		scale = Layout[Elem_Buttons].scale * uiscale;
		Controls[X].pos =  { x + 0.f * scale, y + 64.f * scale };
		Controls[Y].pos =  { x + 64.f * scale, y + 0.f * scale };
		Controls[B].pos =  { x + 128.f * scale, y + 64.f * scale };
		Controls[A].pos =  { x + 64.f * scale, y + 128.f * scale };
		for (int control = X; control <= A; control++)
			Controls[control].size = { 64.f * scale, 64.f * scale };
	}

	// Start
	scale = Layout[Elem_Start].scale * uiscale;
	Controls[Start].pos =   { Layout[Elem_Start].x * dcw - dx, Layout[Elem_Start].y * 480.f };
	Controls[Start].size =  { Layout[Elem_Start].dw * scale, Layout[Elem_Start].dh * scale };

	// Left trigger
	scale = Layout[Elem_LT].scale * uiscale;
	Controls[LeftTrigger].pos = { Layout[Elem_LT].x * dcw - dx, Layout[Elem_LT].y * 480.f };
	Controls[LeftTrigger].size = { Layout[Elem_LT].dw * scale, Layout[Elem_LT].dh * scale };

	// Right trigger
	scale = Layout[Elem_RT].scale * uiscale;
	Controls[RightTrigger].pos =  { Layout[Elem_RT].x * dcw - dx, Layout[Elem_RT].y * 480.f };
	Controls[RightTrigger].size = { Layout[Elem_RT].dw * scale, Layout[Elem_RT].dh * scale };

	// Analog
	x = Layout[Elem_Analog].x * dcw - dx;
	y = Layout[Elem_Analog].y * 480.f;
	scale = Layout[Elem_Analog].scale * uiscale;
	Controls[AnalogArea].pos =   { x, y };
	Controls[AnalogArea].size =  { Layout[Elem_Analog].dw * scale, Layout[Elem_Analog].dh * scale };
	Controls[AnalogStick].pos =  { x + 32.f * scale, y + 32.f * scale };
	Controls[AnalogStick].size = { 64.f * scale, 64.f * scale };

	// Fast forward
	scale = Layout[Elem_FForward].scale * uiscale;
	Controls[FastForward].pos =  { Layout[Elem_FForward].x * dcw - dx, Layout[Elem_FForward].y * 480.f };
	Controls[FastForward].size = { Layout[Elem_FForward].dw * scale, Layout[Elem_FForward].dh * scale };

	// ARCADE
	// Button 4
	scale = Layout[Elem_Btn4].scale * uiscale;
	Controls[Btn4].pos =  { Layout[Elem_Btn4].x * dcw - dx, Layout[Elem_Btn4].y * 480.f };
	Controls[Btn4].size = { Layout[Elem_Btn4].dw * scale, Layout[Elem_Btn4].dh * scale };
	// Button 5
	scale = Layout[Elem_Btn5].scale * uiscale;
	Controls[Btn5].pos =  { Layout[Elem_Btn5].x * dcw - dx, Layout[Elem_Btn5].y * 480.f };
	Controls[Btn5].size = { Layout[Elem_Btn5].dw * scale, Layout[Elem_Btn5].dh * scale };

	// Service Mode
	scale = Layout[Elem_ServiceMode].scale * uiscale;
	Controls[ServiceMode].pos =  { Layout[Elem_ServiceMode].x * dcw - dx, Layout[Elem_ServiceMode].y * 480.f };
	Controls[ServiceMode].size = { Layout[Elem_ServiceMode].dw * scale, Layout[Elem_ServiceMode].dh * scale };

	// Insert Card
	scale = Layout[Elem_InsertCard].scale * uiscale;
	Controls[InsertCard].pos =  { Layout[Elem_InsertCard].x * dcw - dx, Layout[Elem_InsertCard].y * 480.f };
	Controls[InsertCard].size = { Layout[Elem_InsertCard].dw * scale, Layout[Elem_InsertCard].dh * scale };

	// Button 6 (macro)
	scale = Layout[Elem_Btn6].scale * uiscale;
	Controls[Btn6].pos =  { Layout[Elem_Btn6].x * dcw - dx, Layout[Elem_Btn6].y * 480.f };
	Controls[Btn6].size = { Layout[Elem_Btn6].dw * scale, Layout[Elem_Btn6].dh * scale };
}

void applyUiScale() {
	for (auto& element : Layout)
		element.applyUiScale();
}

static void loadLayout()
{
	for (auto& element : Layout) {
		element.reset();
		element.load();
	}
	applyLayout();
}

static void saveLayout()
{
	config::setAutoSave(false);
	for (auto& element : Layout)
		element.save();
	config::setAutoSave(false);
}

static void resetLayout()
{
	for (auto& element : Layout)
		element.reset();
	applyLayout();
}

Element layoutHitTest(float x, float y)
{
	for (const auto& element : Layout)
	{
		const Element id = static_cast<Element>(&element - &Layout[0]);
		// macro mode uses the separate attack buttons and no diamond, classic mode the opposite
		if (MacrosOn ? (id == Elem_Buttons || id == Elem_ServiceMode || id == Elem_InsertCard) : id >= Elem_Btn6)
			continue;
		if (element.hitTest(x, y))
			return id;
	}
	return Elem_None;
}

void translateElement(Element element, float dx, float dy)
{
	LayoutElement& e = Layout[element];
	e.x += dx;
	e.y += dy;
	applyLayout();
}

void scaleElement(Element element, float factor)
{
	LayoutElement& e = Layout[element];
	float dx = e.w * e.scale * (factor - 1.f) / 2.f;
	float dy = e.h * e.scale * (factor - 1.f) / 2.f;
	e.scale *= factor;
	// keep centered
	translateElement(element, -dx, -dy);
}

void loadImage(const std::string& path)
{
	if (path.empty()) {
		config::saveStr(CFG_SECTION, getButtonsCfgName(), "");
		loadOSDButtons();
	}
	else if (loadOSDButtons(path)) {
		config::saveStr(CFG_SECTION, getButtonsCfgName(), path);
	}
}

static void enableAllControls()
{
	for (auto& control : Controls)
		control.disabled = false;
	if (MacrosOn)
	{
		// the dash buttons are not used any more
		Controls[ServiceMode].disabled = true;
		Controls[InsertCard].disabled = true;
	}
}

static void disableControl(ControlId ctrlId)
{
#ifdef TARGET_IPHONE
	if (ctrlId == Up || ctrlId == Down)
		// Needed to pause the emulator
		return;
#endif

	Controls[ctrlId].disabled = true;
	switch (ctrlId)
	{
	case Left:
		Controls[LeftUp].disabled = true;
		Controls[LeftDown].disabled = true;
		break;
	case Right:
		Controls[RightUp].disabled = true;
		Controls[RightDown].disabled = true;
		break;
	case Up:
		Controls[LeftUp].disabled = true;
		Controls[RightUp].disabled = true;
		break;
	case Down:
		Controls[LeftDown].disabled = true;
		Controls[RightDown].disabled = true;
		break;
	case AnalogArea:
	case AnalogStick:
		Controls[AnalogArea].disabled = true;
		Controls[AnalogStick].disabled = true;
		break;
	default:
		break;
	}
}

void startGame()
{
	serviceMode = false;
	MacrosOn = settings.platform.isConsole();
	enableAllControls();
	if (Controls[Left].pos.x != 0.f)
		loadLayout();	// positions depend on the mode
	setButtonMap();
	bool enableTouchMouse = false;
	if (settings.platform.isConsole())
	{
		disableControl(AnalogArea);
		switch (config::MapleMainDevices[0])
		{
		case MDT_LightGun:
			enableTouchMouse = true;
			disableControl(AnalogArea);
			disableControl(LeftTrigger);
			disableControl(RightTrigger);
			disableControl(A);
			disableControl(X);
			disableControl(Y);
			break;
		case MDT_AsciiStick:
			// TODO add CZ
			disableControl(AnalogArea);
			disableControl(LeftTrigger);
			disableControl(RightTrigger);
			break;
		case MDT_PopnMusicController:
			// TODO add C btn
			disableControl(AnalogArea);
			disableControl(LeftTrigger);
			disableControl(RightTrigger);
			break;
		case MDT_RacingController:
			disableControl(X);
			disableControl(Y);
			break;
		default:
			break;
		}
	}
	else
	{
		// arcade game
		disableControl(Btn6);
		if (!card_reader::readerAvailable())
			disableControl(InsertCard);
		if (settings.platform.isAtomiswave()) {
			disableControl(Btn5);
		}
		else if (settings.platform.isSystemSP())
		{
			disableControl(Btn4);
			disableControl(Btn5);
		}
		if (NaomiGameInputs != nullptr)
		{
			bool fullAnalog = false;
			bool rt = false;
			bool lt = false;
			for (const auto& axis : NaomiGameInputs->axes)
			{
				if (axis.name == nullptr)
					break;
				switch (axis.axis)
				{
				case 0:
				case 1:
					fullAnalog = true;
					break;
				case 4:
					rt = true;
					break;
				case 5:
					lt = true;
					break;
				}
			}
			if (!fullAnalog)
				disableControl(AnalogArea);
			if (!lt)
				disableControl(LeftTrigger);
			else
				disableControl(Btn5);
			if (!rt)
				disableControl(RightTrigger);
			else
				disableControl(Btn4);
			u32 usedButtons = 0;
			for (const auto& button : NaomiGameInputs->buttons)
			{
				if (button.name == nullptr)
					break;
				usedButtons |= button.source;
			}
			if (settings.platform.isAtomiswave())
			{
				// button order: A B X Y B4
				if ((usedButtons & AWAVE_BTN0_KEY) == 0 || settings.input.lightgunGame)
					disableControl(A);
				if ((usedButtons & AWAVE_BTN1_KEY) == 0)
					disableControl(B);
				if ((usedButtons & AWAVE_BTN2_KEY) == 0)
					disableControl(X);
				if ((usedButtons & AWAVE_BTN3_KEY) == 0)
					disableControl(Y);
				if ((usedButtons & AWAVE_BTN4_KEY) == 0)
					disableControl(Btn4);
				if ((usedButtons & AWAVE_UP_KEY) == 0)
					disableControl(Up);
				if ((usedButtons & AWAVE_DOWN_KEY) == 0)
					disableControl(Down);
				if ((usedButtons & AWAVE_LEFT_KEY) == 0)
					disableControl(Left);
				if ((usedButtons & AWAVE_RIGHT_KEY) == 0)
					disableControl(Right);
				if ((usedButtons & AWAVE_START_KEY) == 0)
					disableControl(Start);
			}
			else if (settings.platform.isSystemSP())
			{
				if ((usedButtons & DC_BTN_A) == 0)
					disableControl(A);
				if ((usedButtons & DC_BTN_B) == 0)
					disableControl(B);
				if ((usedButtons & DC_BTN_C) == 0)
					disableControl(X);
				if ((usedButtons & DC_BTN_X) == 0)
					disableControl(Y);
				if ((usedButtons & DC_DPAD_UP) == 0)
					disableControl(Up);
				if ((usedButtons & DC_DPAD_DOWN) == 0)
					disableControl(Down);
				if ((usedButtons & DC_DPAD_LEFT) == 0)
					disableControl(Left);
				if ((usedButtons & DC_DPAD_RIGHT) == 0)
					disableControl(Right);
				if ((usedButtons & DC_BTN_START) == 0)
					disableControl(Start);
			}
			else
			{
				if ((usedButtons & NAOMI_BTN0_KEY) == 0 || settings.input.lightgunGame)
					disableControl(A);
				if ((usedButtons & (NAOMI_BTN1_KEY | NAOMI_RELOAD_KEY)) == 0)
					disableControl(B);
				else if (settings.input.lightgunGame
						&& (usedButtons & NAOMI_RELOAD_KEY) != 0
						&& (usedButtons & NAOMI_BTN1_KEY) == 0)
					// Remap button 1 to reload for lightgun games that need it
					buttonMap[B] = DC_BTN_RELOAD;
				if ((usedButtons & NAOMI_BTN2_KEY) == 0)
					// C
					disableControl(X);
				if ((usedButtons & NAOMI_BTN3_KEY) == 0)
					// X
					disableControl(Y);
				if ((usedButtons & NAOMI_BTN4_KEY) == 0)
					// Y
					disableControl(Btn4);
				if ((usedButtons & NAOMI_BTN5_KEY) == 0)
					// Z
					disableControl(Btn5);
				if ((usedButtons & NAOMI_UP_KEY) == 0)
					disableControl(Up);
				if ((usedButtons & NAOMI_DOWN_KEY) == 0)
					disableControl(Down);
				if ((usedButtons & NAOMI_LEFT_KEY) == 0)
					disableControl(Left);
				if ((usedButtons & NAOMI_RIGHT_KEY) == 0)
					disableControl(Right);
				if ((usedButtons & NAOMI_START_KEY) == 0)
					disableControl(Start);
			}
		}
		else
		{
			if (settings.input.lightgunGame)
			{
				disableControl(A);
				disableControl(X);
				disableControl(Y);
				disableControl(Btn4);
				disableControl(Btn5);
				disableControl(AnalogArea);
				disableControl(LeftTrigger);
				disableControl(RightTrigger);
				disableControl(Up);
				disableControl(Down);
				disableControl(Left);
				disableControl(Right);
			}
			else
			{
				// all analog games *should* have an input description
				disableControl(AnalogArea);
				disableControl(LeftTrigger);
				disableControl(RightTrigger);
			}
		}
		if (settings.input.lightgunGame || settings.input.mouseGame)
			enableTouchMouse = true;
	}
	std::shared_ptr<TouchMouse> touchMouse = GamepadDevice::GetGamepad<TouchMouse>();
	if (touchMouse != nullptr)
	{
		if (enableTouchMouse) {
			if (touchMouse->maple_port() == -1)
				touchMouse->set_maple_port(0);
		}
		else {
			if (touchMouse->maple_port() == 0)
				touchMouse->set_maple_port(-1);
		}
	}
}

void resetEditing() {
	resetLayout();
}

void startEditing()
{
	enableAllControls();
	show();
	setEditMode(true);
}

void pauseEditing() {
	setEditMode(false);
}

static void stopEditing(bool canceled)
{
	setEditMode(false);
	if (canceled)
		loadLayout();
	else
		saveLayout();
}

}	// namespace vgamepad

#endif // __ANDROID__ || TARGET_IPHONE
