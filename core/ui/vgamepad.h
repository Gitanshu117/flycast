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
#pragma once
#include "types.h"
#include "gui_util.h"

namespace vgamepad
{
enum ControlId : int
{
	None = -1,
	Left,
	Up,
	Right,
	Down,
	X,
	Y,
	B,
	A,
	Start,
	LeftTrigger,
	RightTrigger,
	AnalogArea,
	AnalogStick,
	FastForward,

	Btn4,
	Btn5,
	ServiceMode,
	InsertCard,
	Btn6,

	LeftUp,
	RightUp,
	LeftDown,
	RightDown,
	
	_Count,
	_VisibleCount = LeftUp,
};

enum Element
{
	Elem_None = -1,
	Elem_DPad,
	Elem_Buttons,
	Elem_Start,
	Elem_LT,
	Elem_RT,
	Elem_Analog,
	Elem_FForward,
	Elem_Btn4,
	Elem_Btn5,
	Elem_ServiceMode,
	Elem_InsertCard,
	Elem_Btn6,
	Elem_AtkX,
	Elem_AtkY,
	Elem_AtkB,
	Elem_AtkA,
};

// Overlap support: touching where two or more attack buttons overlap
// returns a combo id (ComboBase + bitmask of the attack buttons under the finger)
constexpr int ComboBase = 100;

inline bool isComboId(int id) {
	return id > ComboBase && id < ComboBase + 64;
}

// bit index of an attack button (X, Y, B, A, LT, RT), or -1 for any other control
inline int attackBit(int control)
{
	switch (control)
	{
	case X: return 0;
	case Y: return 1;
	case B: return 2;
	case A: return 3;
	case LeftTrigger: return 4;
	case RightTrigger: return 5;
	default: return -1;
	}
}

inline ControlId comboMember(int bit)
{
	static const ControlId members[6] = { X, Y, B, A, LeftTrigger, RightTrigger };
	return members[bit];
}

class ImguiVGamepadTexture : public ImguiTexture
{
public:
	ImTextureID getId() override;
};

#if defined(__ANDROID__) || defined(TARGET_IPHONE)

void show();
void hide();
void draw();
void startEditing();
void pauseEditing();
void setEditMode(bool editing);
void resetEditing();
void displayCommands();
void loadImage(const std::string& path);
void startGame();

ControlId hitTest(float x, float y);
u32 controlToDcKey(ControlId control);
void setAnalogStick(float x, float y);
float getControlWidth(ControlId);
void toggleServiceMode();
bool macrosEnabled();
bool isFacingRight();
void toggleFacing();
void setActiveMacro(int controlId);

void applyUiScale();
Element layoutHitTest(float x, float y);
void translateElement(Element element, float dx, float dy);
void scaleElement(Element element, float factor);

#else

static inline void show() {}
static inline void hide() {}
static inline void draw() {}
static inline void startEditing() {}
static inline void pauseEditing() {}
static inline void displayCommands() {}
static inline void applyUiScale() {}
static inline void loadImage(const std::string& path) {}
static inline void startGame() {}
static inline bool macrosEnabled() { return false; }
static inline bool isFacingRight() { return true; }
static inline void toggleFacing() {}
static inline void setActiveMacro(int) {}

#endif
}	// namespace vgamepad
