// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0

#include "VR/PadXRSettingsModel.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace VR::PadXRSettings
{
	namespace
	{
		constexpr const char* kKey = kPadMotionKey;

		constexpr const char* kTitle = "Use the VR controllers as the game pad";
		constexpr const char* kProfileClause = "A game's profile can still turn it off for that game.";
		constexpr const char* kLayerLabel = "All games";

		const char* InputName(PadXR::Motion::Input in)
		{
			using I = PadXR::Motion::Input;
			switch (in)
			{
				case I::A: return "A button";
				case I::B: return "B button";
				case I::X: return "X button";
				case I::Y: return "Y button";
				case I::LeftGrip: return "Left grip";
				case I::RightGrip: return "Right grip";
				case I::LeftTrigger: return "Left trigger";
				case I::RightTrigger: return "Right trigger";
				case I::LeftStickClick: return "Left stick click";
				case I::RightStickClick: return "Right stick click";
				case I::LeftStick: return "Left stick";
				case I::RightStick: return "Right stick";
				default: return "";
			}
		}

		const char* NoteText(PadXR::Motion::MapNote n)
		{
			using N = PadXR::Motion::MapNote;
			switch (n)
			{
				case N::DpadInDigitalMode: return "Also the D-pad while the pad is in digital mode";
				case N::NotWhileHeadDrives: return "Not used while your head drives the camera";
				default: return "";
			}
		}

		PadXR::Motion::MapInput RemapInput(const PadXR::Motion::MapRow& row)
		{
			using MI = PadXR::Motion::MapInput;
			if (row.second != PadXR::Motion::Input::None)
				return row.first == PadXR::Motion::Input::X ? MI::ChordXY : MI::ChordAB;
			return static_cast<MI>(static_cast<int>(row.first) - 1);
		}

		std::vector<MapLine> Lines(const PadXR::Motion::PadMap& map)
		{
			std::vector<MapLine> out;
			for (PadXR::Motion::MapRow row : PadXR::Motion::MapTable())
			{
				const size_t mi = static_cast<size_t>(RemapInput(row));
				if (const s8 t = map[mi]; t != PadXR::Motion::DefaultPadMap()[mi])
				{
					row.button = (t >= 0 && t < PadXR::kButtonBits) ? t : -1;
					row.stick = t == PadXR::Motion::kToLeftStick ? 0 : t == PadXR::Motion::kToRightStick ? 1 : -1;
					row.note = row.stick == 0 ? PadXR::Motion::MapNote::DpadInDigitalMode :
							   row.stick == 1 ? PadXR::Motion::MapNote::NotWhileHeadDrives : PadXR::Motion::MapNote::None;
				}
				MapLine l;
				l.input = InputName(row.first);
				if (row.second != PadXR::Motion::Input::None)
					l.input += std::string(" + ") + InputName(row.second);
				if (row.button >= 0)
					l.button = PadXR::kButtonNames[static_cast<size_t>(row.button)];
				else if (row.stick < 0)
					l.button = "Nothing";
				else
					l.button = row.stick == 0 ? "Left analog stick" : "Right analog stick";
				l.note = NoteText(row.note);
				out.push_back(std::move(l));
			}
			return out;
		}

		std::string Heading(u32 player, const std::string& pad, bool two)
		{
			return "Player " + std::to_string(player) + (two ? " (pads " : " (pad ") + pad + ")";
		}
	}

	bool ReadPadMotion(const BoolGetter& get)
	{
		return get(kSection, kKey, kPadMotionDefault);
	}

	void WritePadMotion(const BoolSetter& set, bool on)
	{
		set(kSection, kKey, on);
	}

	Applies PadMotionApplies()
	{
		return Applies::Now;
	}

	std::string SwitchTitle()
	{
		return kTitle;
	}

	std::string SwitchHint(Applies when)
	{
		std::string s = when == Applies::Now ? "Takes effect at once, also while a game is running. " :
											   "Takes effect the next time a game starts. ";
		return s + kProfileClause;
	}

	std::string StateWord(bool on)
	{
		return on ? "On" : "Off";
	}

	QuickRow QuickMenuRow(bool on)
	{
		QuickRow r;
		r.title = "Controllers as Game Pad";
		r.summary = std::string(kLayerLabel) + (on ? ". The VR controllers press the pad's buttons." :
													 ". The VR controllers leave the pad alone.");
		return r;
	}

	MapView BuildMapView(bool game_running, const PadXR::SeatPortMap& live, bool pad_motion_on)
	{
		return BuildMapView(game_running, live, pad_motion_on, PadXR::Motion::DefaultPadMap());
	}

	MapView BuildMapView(bool game_running, const PadXR::SeatPortMap& live, bool pad_motion_on, const PadXR::Motion::PadMap& map)
	{
		MapView v;
		const PadXR::SeatPortMap def = PadXR::ResolveSeatPorts({});
		const PadXR::SeatPortMap& m = game_running ? live : def;
		v.intro = game_running ? "Each player uses their own two controllers." :
								 "No game is running. Seats are assigned when a game starts; this is the default layout.";
		if (!pad_motion_on)
			v.intro += " The switch is off, so the controllers press nothing.";
		const std::vector<MapLine> lines = Lines(map);
		for (u32 seat = 0; seat < PadXR::kSeatMapSeats; seat++)
		{
			if (m.port[seat] == PadXR::kNoPort)
				continue;
			SeatView s;
			s.seat = seat;
			s.player = seat + 1;
			s.pad = PadXR::PortLabel(m.port[seat]);
			const bool two = m.port2[seat] != PadXR::kNoPort;
			if (two)
				s.pad += std::string(" + ") + PadXR::PortLabel(m.port2[seat]);
			s.heading = Heading(s.player, s.pad, two);
			s.lines = lines;
			v.seats.push_back(std::move(s));
		}
		return v;
	}

	namespace
	{
		namespace ST = PadXR::SnapTurn;
		constexpr const char* kNoEffect = " No game using snap turn is running, so this has no effect right now.";

		std::string Trimmed(const std::string& v)
		{
			std::string t;
			for (const char c : v)
				if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
					t += static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
			return t;
		}
	}

	ST::TurnOption ResolveTurnOption(const std::string& style, int deg)
	{
		ST::TurnOption o;
		const std::string t = Trimmed(style);
		const std::string def = kGamepadTurnDefault;
		if (t == "snap" || t == "smooth")
			o.pad = t == "snap" ? ST::PadTurn::Snap : ST::PadTurn::Smooth;
		else if (t == "controller")
			o.pad = ST::PadTurn::Controller;
		else
		{
			o.pad = def == "smooth" ? ST::PadTurn::Smooth : ST::PadTurn::Snap;
			o.pad_unknown = true;
		}
		if (ST::IsAngleChoice(deg))
			o.deg = deg;
		else
		{
			o.deg = kSnapDegreesDefault;
			o.deg_unknown = true;
		}
		return o;
	}

	ST::PadTurn ReadGamepadTurn(const StringGetter& get)
	{
		return ResolveTurnOption(get(kSection, kGamepadTurnKey, kGamepadTurnDefault), kSnapDegreesDefault).pad;
	}

	void WriteGamepadTurn(const StringSetter& set, ST::PadTurn pad)
	{
		set(kSection, kGamepadTurnKey, GamepadTurnValue(pad));
	}

	int ReadSnapDegrees(const IntGetter& get)
	{
		return ResolveTurnOption(kGamepadTurnDefault, get(kSection, kSnapDegreesKey, kSnapDegreesDefault)).deg;
	}

	void WriteSnapDegrees(const IntSetter& set, int deg)
	{
		set(kSection, kSnapDegreesKey, ST::IsAngleChoice(deg) ? deg : kSnapDegreesDefault);
	}

	int NextSnapDegrees(int deg)
	{
		const size_t n = std::size(ST::kAngleChoices);
		for (size_t i = 0; i < n; i++)
			if (ST::kAngleChoices[i] == deg)
				return ST::kAngleChoices[(i + 1) % n];
		return kSnapDegreesDefault;
	}

	const char* GamepadTurnValue(ST::PadTurn pad)
	{
		switch (pad)
		{
			case ST::PadTurn::Snap: return "snap";
			case ST::PadTurn::Smooth: return "smooth";
			case ST::PadTurn::Controller: return "controller";
		}
		return "snap";
	}

	ST::PadTurn NextGamepadTurn(ST::PadTurn pad)
	{
		const size_t n = std::size(ST::kPadTurnChoices);
		for (size_t i = 0; i < n; i++)
			if (ST::kPadTurnChoices[i] == pad)
				return ST::kPadTurnChoices[(i + 1) % n];
		return ST::kPadTurnChoices[0];
	}

	ST::PadTurn OtherGamepadTurn(ST::PadTurn pad)
	{
		switch (pad)
		{
			case ST::PadTurn::Snap: return ST::PadTurn::Smooth;
			case ST::PadTurn::Smooth: return ST::PadTurn::Snap;
			case ST::PadTurn::Controller: return ST::PadTurn::Snap;
		}
		return ST::PadTurn::Snap;
	}

	std::string GamepadTurnLabel() { return "Right stick on a gamepad"; }
	std::string GamepadTurnName(ST::PadTurn pad)
	{
		switch (pad)
		{
			case ST::PadTurn::Snap: return "Snap turn";
			case ST::PadTurn::Smooth: return "Smooth turn";
			case ST::PadTurn::Controller: return "Controller";
		}
		return "Snap turn";
	}
	std::string SnapAngleLabel() { return "Snap turn angle"; }
	std::string SnapAngleName(int deg) { return std::to_string(deg) + " degrees"; }

	std::string TurnHint()
	{
		return "In games where your head drives the camera and the game uses snap turn: a gamepad's right stick either snap "
			   "turns or turns smoothly as the game does, and the VR controller's stick snap turns. Controller: every right "
			   "stick, the VR controller's too, steers the view as the game does while you move it, and your head steers "
			   "again when you let go. Takes effect at once, also while a game is running.";
	}

	QuickRow GamepadTurnRow(ST::PadTurn pad, bool in_effect)
	{
		QuickRow r;
		r.title = GamepadTurnLabel() + ": " + GamepadTurnName(pad);
		r.summary = std::string(kLayerLabel);
		switch (pad)
		{
			case ST::PadTurn::Snap: r.summary += ". A flick of a gamepad's right stick snap turns you."; break;
			case ST::PadTurn::Smooth:
				r.summary += ". A gamepad's right stick turns smoothly, as the game does. The VR controller's stick still snap turns.";
				break;
			case ST::PadTurn::Controller:
				r.summary += ". The right stick, a gamepad's or the VR controller's, steers the view as the game does while you "
							 "move it; your head steers again when you let go.";
				break;
		}
		if (!in_effect)
			r.summary += kNoEffect;
		return r;
	}

	QuickRow SnapAngleRow(int deg, bool in_effect)
	{
		QuickRow r;
		r.title = SnapAngleLabel() + ": " + SnapAngleName(deg);
		r.summary = std::string(kLayerLabel) + ". How far each flick of the right stick turns you.";
		if (!in_effect)
			r.summary += kNoEffect;
		return r;
	}

	std::vector<std::string> AllText()
	{
		std::vector<std::string> all = {SwitchTitle(), SwitchHint(Applies::Now), SwitchHint(Applies::NextGameStart),
			StateWord(true), StateWord(false)};
		for (const bool on : {true, false})
		{
			const QuickRow r = QuickMenuRow(on);
			all.push_back(r.title);
			all.push_back(r.summary);
		}
		all.push_back(GamepadTurnLabel());
		all.push_back(SnapAngleLabel());
		all.push_back(TurnHint());
		for (const bool in_effect : {true, false})
		{
			for (const PadXR::SnapTurn::PadTurn pad : PadXR::SnapTurn::kPadTurnChoices)
			{
				all.push_back(GamepadTurnName(pad));
				const QuickRow r = GamepadTurnRow(pad, in_effect);
				all.push_back(r.title);
				all.push_back(r.summary);
			}
			for (const int deg : PadXR::SnapTurn::kAngleChoices)
			{
				all.push_back(SnapAngleName(deg));
				const QuickRow r = SnapAngleRow(deg, in_effect);
				all.push_back(r.title);
				all.push_back(r.summary);
			}
		}
		PadXR::SeatPortMap four;
		four.port = {0, 1, 2, 3};
		four.port2 = {1, PadXR::kNoPort, PadXR::kNoPort, PadXR::kNoPort};
		for (const bool running : {true, false})
		{
			for (const bool on : {true, false})
			{
				const MapView v = BuildMapView(running, four, on);
				all.push_back(v.intro);
				for (const SeatView& s : v.seats)
				{
					all.push_back(s.heading);
					for (const MapLine& l : s.lines)
					{
						all.push_back(l.input);
						all.push_back(l.button);
						if (!l.note.empty())
							all.push_back(l.note);
					}
				}
			}
		}
		std::sort(all.begin(), all.end());
		all.erase(std::unique(all.begin(), all.end()), all.end());
		return all;
	}
}
