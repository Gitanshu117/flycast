/*
	Copyright 2024 flyinghead

	This file is part of Flycast.

    Flycast is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    Flycast is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Flycast.  If not, see <https://www.gnu.org/licenses/>.
*/
#pragma once
#include "gamepad_device.h"
#include "ui/vgamepad.h"
#include "oslib/i18n.h"
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

class VirtualGamepad : public GamepadDevice
{
public:
	VirtualGamepad(const char *api_name, int maple_port = 0)
		: GamepadDevice(maple_port, api_name, false)
	{
		refreshName();
		_unique_id = "virtual_gamepad_uid";
		input_mapper = std::make_shared<IdentityInputMapping>();
		// hasAnalogStick = true; // TODO has an analog stick but input mapping isn't persisted

		input_mapper->addTrigger(DC_AXIS_LT, false);
		input_mapper->addTrigger(DC_AXIS_RT, false);
	}

	~VirtualGamepad()
	{
		macroStop = true;
		if (macroThread.joinable())
			macroThread.join();
	}

	void refreshName() override
	{
		_name = i18n::Ts("Virtual Gamepad");
	}

	bool is_virtual_gamepad() override {
		return true;
	};

	// normalized coordinates [-1, 1]
	void joystickInput(float x, float y)
	{
		vgamepad::setAnalogStick(x, y);
		int joyx = std::round(x * 32767.f);
		int joyy = std::round(y * 32767.f);
		if (joyx >= 0)
			gamepad_axis_input(DC_AXIS_RIGHT, joyx);
		else
			gamepad_axis_input(DC_AXIS_LEFT, -joyx);
		if (joyy >= 0)
			gamepad_axis_input(DC_AXIS_DOWN, joyy);
		else
			gamepad_axis_input(DC_AXIS_UP, -joyy);
	}

	void releaseAll()
	{
		macroStop = true;
		for (int& count : holdCount)
			count = 0;
		for (int i = 0; i < 32; i++)
			if (buttonState & (1 << i))
				gamepad_btn_input(1 << i, false);
		buttonState = 0;
		joystickInput(0, 0);
		gamepad_axis_input(DC_AXIS_LT, -32768);
		gamepad_axis_input(DC_AXIS_RT, -32768);
		if (previousFastForward)
			gamepad_btn_input(EMU_BTN_FFORWARD, false);
		previousFastForward = false;
	}

	virtual bool handleButtonInput(u32& state, u32 key, bool pressed) {
		// can be overridden in derived classes to handle specific key combos
		// (iOS up+down or left+right)
		return false;
	}

	void buttonInput(vgamepad::ControlId controlId, bool pressed)
	{
		if (vgamepad::isComboId(controlId))
		{
			// finger on overlapping attack buttons: press/release all of them
			const int mask = controlId - vgamepad::ComboBase;
			for (int bit = 0; bit < 6; bit++)
				if (mask & (1 << bit))
					buttonInput(vgamepad::comboMember(bit), pressed);
			return;
		}
		const int slot = vgamepad::attackBit(controlId);
		if (slot >= 0)
		{
			// several fingers can hold the same attack button: only the first
			// press and the last release reach the emulator
			if (pressed) {
				if (holdCount[slot]++ > 0)
					return;
			}
			else if (holdCount[slot] > 0) {
				if (--holdCount[slot] > 0)
					return;
			}
		}
		if (vgamepad::macrosEnabled() && handleMacroButton(controlId, pressed))
			return;
		u32 kcode = vgamepad::controlToDcKey(controlId);
		if (kcode == 0)
			return;
		if (handleButtonInput(buttonState, kcode, pressed))
			return;
		if (kcode == DC_AXIS_LT) {
			gamepad_axis_input(DC_AXIS_LT, pressed ? 32767 : -32768);
		}
		else if (kcode == DC_AXIS_RT) {
			gamepad_axis_input(DC_AXIS_RT, pressed ? 32767 : -32768);
		}
		else if (kcode == EMU_BTN_SRVMODE) {
			if (pressed)
				vgamepad::toggleServiceMode();
		}
		else
		{
			if (kcode <= DC_BTN_BITMAPPED_LAST)
			{
				if (pressed)
					buttonState |= kcode;
				else
					buttonState &= ~kcode;
			}
			if ((kcode & (DC_DPAD_LEFT | DC_DPAD_RIGHT)) != 0
				&& (kcode & (DC_DPAD_UP | DC_DPAD_DOWN)) != 0)
			{
				// diagonals
				gamepad_btn_input(kcode & (DC_DPAD_LEFT | DC_DPAD_RIGHT), pressed);
				gamepad_btn_input(kcode & (DC_DPAD_UP | DC_DPAD_DOWN), pressed);
			}
			else
			{
				if (kcode == EMU_BTN_FFORWARD)
					previousFastForward = pressed;
				gamepad_btn_input(kcode, pressed);
			}
		}
	}

private:
	u32 buttonState = 0;
	bool previousFastForward = false;
	int holdCount[6] {};

	// ---------------- Macro buttons ----------------
	// One step = hold these keys for this many frames (1 frame = 1/60 s).
	struct MacroStep
	{
		u32 keys;		// DC_DPAD_* and DC_BTN_* flags to hold
		bool lt;		// hold left trigger  (HP)
		bool rt;		// hold right trigger (HK)
		int frames;
	};

	std::thread macroThread;
	std::atomic<bool> macroBusy { false };
	std::atomic<bool> macroStop { false };

	// EDIT HERE to change what each macro button does.
	// F = forward, B = back, D = down (for a character facing right;
	// they are mirrored automatically when facing left).
	// LP = X, MP = Y, LK = A, MK = B
	static std::vector<MacroStep> macroFor(vgamepad::ControlId id)
	{
		const u32 F = DC_DPAD_RIGHT;
		const u32 B = DC_DPAD_LEFT;
		const u32 D = DC_DPAD_DOWN;
		// frames the last direction of a motion stays held: tap an attack button
		// during this window to finish the move (60 frames = 1 second)
		const int HOLD = 10;
		switch (id)
		{
		case vgamepad::Btn4:		// quarter circle forward (no attack)
			return { { D, false, false, 2 }, { D | F, false, false, 2 }, { F, false, false, HOLD } };
		case vgamepad::Btn5:		// quarter circle back (no attack)
			return { { D, false, false, 2 }, { D | B, false, false, 2 }, { B, false, false, HOLD } };
		case vgamepad::Btn6:		// dragon punch motion: forward, down, down-forward (no attack)
			return { { F, false, false, 2 }, { D, false, false, 2 }, { D | F, false, false, HOLD } };
		case vgamepad::ServiceMode:	// forward dash
			return { { F, false, false, 2 }, { 0, false, false, 2 }, { F, false, false, 2 } };
		case vgamepad::InsertCard:	// back dash
			return { { B, false, false, 2 }, { 0, false, false, 2 }, { B, false, false, 2 } };
		default:
			return {};
		}
	}

	static u32 mirrorKeys(u32 keys)
	{
		const u32 L = DC_DPAD_LEFT;
		const u32 R = DC_DPAD_RIGHT;
		u32 out = keys & ~(L | R);
		if (keys & L)
			out |= R;
		if (keys & R)
			out |= L;
		return out;
	}

	void macroApply(u32 from, u32 to)
	{
		for (int i = 0; i < 32; i++)
		{
			const u32 bit = 1u << i;
			if ((from & bit) && !(to & bit))
				gamepad_btn_input(bit, false);
			else if (!(from & bit) && (to & bit))
				gamepad_btn_input(bit, true);
		}
	}

	void playMacro(vgamepad::ControlId id)
	{
		if (macroBusy)
			return;		// ignore taps while a macro is running
		std::vector<MacroStep> steps = macroFor(id);
		if (steps.empty())
			return;
		if (macroThread.joinable())
			macroThread.join();
		const bool facingRight = vgamepad::isFacingRight();
		macroBusy = true;
		macroStop = false;
		macroThread = std::thread([this, steps, facingRight]()
		{
			u32 held = 0;
			bool ltHeld = false;
			bool rtHeld = false;
			for (const MacroStep& step : steps)
			{
				if (macroStop)
					break;
				u32 keys = facingRight ? step.keys : mirrorKeys(step.keys);
				macroApply(held, keys);
				held = keys;
				if (step.lt != ltHeld) {
					ltHeld = step.lt;
					gamepad_axis_input(DC_AXIS_LT, ltHeld ? 32767 : -32768);
				}
				if (step.rt != rtHeld) {
					rtHeld = step.rt;
					gamepad_axis_input(DC_AXIS_RT, rtHeld ? 32767 : -32768);
				}
				std::this_thread::sleep_for(std::chrono::microseconds(16667 * step.frames));
			}
			macroApply(held, 0);
			if (ltHeld)
				gamepad_axis_input(DC_AXIS_LT, -32768);
			if (rtHeld)
				gamepad_axis_input(DC_AXIS_RT, -32768);
			macroBusy = false;
		});
	}

	// returns true if the control was handled as a macro control
	bool handleMacroButton(vgamepad::ControlId controlId, bool pressed)
	{
		switch (controlId)
		{
		case vgamepad::FastForward:		// repurposed: flip facing
			if (pressed)
				vgamepad::toggleFacing();
			return true;
		case vgamepad::Btn4:
		case vgamepad::Btn5:
		case vgamepad::Btn6:
		case vgamepad::ServiceMode:
		case vgamepad::InsertCard:
			if (pressed)
				playMacro(controlId);
			return true;
		default:
			return false;
		}
	}
};
