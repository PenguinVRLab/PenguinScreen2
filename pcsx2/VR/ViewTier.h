// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "VR/DisplayFit.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace VR::ViewTier
{
	enum class Tier : std::uint8_t
	{
		None = 0,
		Screen,
		Stereo,
		Immersive,
		Projection,
	};

	using Set = std::uint8_t;
	constexpr Set Bit(Tier t) { return static_cast<Set>(1u << static_cast<unsigned>(t)); }
	constexpr bool Has(Set s, Tier t) { return (s & Bit(t)) != 0; }
	inline constexpr std::array<Tier, 4> kHighestFirst = {Tier::Projection, Tier::Immersive, Tier::Stereo, Tier::Screen};

	inline const char* Name(Tier t)
	{
		switch (t)
		{
			case Tier::Screen: return "screen";
			case Tier::Stereo: return "stereo";
			case Tier::Immersive: return "immersive";
			case Tier::Projection: return "projection";
			case Tier::None:
			default: return "none";
		}
	}

	inline const char* MenuWords(Tier t)
	{
		switch (t)
		{
			case Tier::Stereo: return "Screen with depth";
			case Tier::Immersive: return "Screen with head look";
			case Tier::Projection: return "World projection";
			case Tier::Screen:
			case Tier::None:
			default: return "Screen";
		}
	}

	inline char Lower(char c)
	{
		return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
	}

	inline bool EqualsNoCase(std::string_view a, std::string_view b)
	{
		if (a.size() != b.size())
			return false;
		for (size_t i = 0; i < a.size(); i++)
		{
			if (Lower(a[i]) != Lower(b[i]))
				return false;
		}
		return true;
	}

	inline std::string_view Trim(std::string_view s)
	{
		while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
			s.remove_prefix(1);
		while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
			s.remove_suffix(1);
		return s;
	}

	inline std::optional<Tier> Parse(std::string_view text)
	{
		const std::string_view t = Trim(text);
		for (Tier x : kHighestFirst)
		{
			if (EqualsNoCase(t, Name(x)))
				return x;
		}
		return std::nullopt;
	}

	inline std::string Names(Set s)
	{
		std::string out;
		for (Tier t : kHighestFirst)
		{
			if (!Has(s, t))
				continue;
			if (!out.empty())
				out += ", ";
			out += Name(t);
		}
		return out;
	}

	struct Blocks
	{
		bool stereo = false;
		bool camera = false;
		bool projection = false;
	};

	struct Listed
	{
		bool present = false;
		Set named = 0;
	};

	inline Set Possible(const Blocks& b)
	{
		Set s = Bit(Tier::Screen);
		if (b.stereo)
			s |= Bit(Tier::Stereo);
		if (b.camera)
			s |= Bit(Tier::Immersive);
		if (b.projection)
			s |= Bit(Tier::Projection);
		return s;
	}

	inline Tier OldFileFallback(const Blocks& b)
	{
		return b.camera ? Tier::Immersive : (b.stereo ? Tier::Stereo : Tier::Screen);
	}

	inline Set Offered(const Blocks& b, const Listed& l)
	{
		if (!l.present)
			return Bit(OldFileFallback(b));
		Set s = static_cast<Set>(l.named & Possible(b));
		if (s == 0)
			s = Bit(Tier::Screen);
		return s;
	}

	inline const char* BlockOf(Tier t)
	{
		switch (t)
		{
			case Tier::Stereo: return "stereo";
			case Tier::Immersive: return "camera";
			case Tier::Projection: return "projection";
			default: return "";
		}
	}

	inline constexpr const char* kPickSection = "VR";
	inline constexpr const char* kPickKey = "Tier";

	struct Pick
	{
		bool present = false;
		std::string_view text;
	};

	template <typename SI>
	inline Pick ReadPick(const SI* game_layer, std::string* text)
	{
		Pick p;
		if (game_layer && game_layer->GetStringValue(kPickSection, kPickKey, text))
		{
			p.present = true;
			p.text = *text;
		}
		return p;
	}

	template <typename SI>
	inline void WritePick(SI* game_file, Tier t)
	{
		game_file->SetStringValue(kPickSection, kPickKey, Name(t));
	}

	enum class Source : std::uint8_t
	{
		Highest,
		Picked,
	};

	struct Inputs
	{
		bool vr = false;
		std::string_view serial;
		Set offered = 0;
		Pick pick;
		bool stereo_on = true;
		bool head_camera_on = true;
	};

	struct Decision
	{
		bool vr = false;
		Tier wanted = Tier::Screen;
		Tier in_use = Tier::Screen;
		Source source = Source::Highest;
		bool pick_ignored = false;
		bool head_look_switched_off = false;
		bool depth_switched_off = false;
		bool stereo_on = true;
		bool head_camera_on = true;

		bool ProjectionOn() const { return vr && in_use == Tier::Projection; }
	};

	inline Tier Highest(Set s)
	{
		for (Tier t : kHighestFirst)
		{
			if (Has(s, t))
				return t;
		}
		return Tier::Screen;
	}

	inline bool TurnsProfileStereo(Tier t)
	{
		return t >= Tier::Stereo;
	}
	inline bool TurnsHeadLook(Tier t)
	{
		return t >= Tier::Immersive;
	}
	inline bool TurnsProjection(Tier t)
	{
		return t == Tier::Projection;
	}

	inline bool SessionPickHolds(std::string_view pick_serial, std::string_view serial, bool has_profile, bool vm_starting)
	{
		return has_profile && serial == pick_serial && !vm_starting;
	}

	inline DisplayFit::Fit HeadFit(const DisplayFit::Fit& fit, Tier t)
	{
		bool own_angles = TurnsProjection(t);
		if (!own_angles)
			return fit;
		DisplayFit::Fit f = fit;
		f.yaw_scale = 1.0f;
		f.pitch_scale = 1.0f;
		return f;
	}

	inline const char* CameraGate(bool head_camera_on, bool vm_running, bool pose_valid, Tier view)
	{
		if (!head_camera_on)
			return "VR/HeadCamera switch off";
		if (!vm_running)
			return "VM not Running (paused)";
		if (!pose_valid)
			return "no valid head pose published";
		bool view_ok = TurnsHeadLook(view);
		if (!view_ok)
			return view == Tier::None ? "no view decided for this game yet" : "the view in use has no head look (VR quick menu: View)";
		return nullptr;
	}

	inline Decision Decide(const Inputs& in)
	{
		Decision d;
		d.vr = in.vr;
		Set offered = in.offered ? in.offered : Bit(Tier::Screen);
		d.wanted = Highest(offered);
		d.source = Source::Highest;
		if (in.pick.present)
		{
			const std::optional<Tier> t = Parse(in.pick.text);
			if (t.has_value() && Has(offered, t.value()))
			{
				d.wanted = t.value();
				d.source = Source::Picked;
			}
			else
			{
				d.pick_ignored = true;
			}
		}
		d.in_use = d.wanted;
		d.head_look_switched_off = TurnsHeadLook(d.in_use) && !in.head_camera_on;
		d.depth_switched_off = TurnsProfileStereo(d.in_use) && !in.stereo_on;
		d.stereo_on = in.stereo_on;
		d.head_camera_on = in.head_camera_on;
		return d;
	}

	inline std::string VerdictLine(const Decision& d, std::string_view serial)
	{
		std::string s = "(VR) view for this game: ";
		s += MenuWords(d.in_use);
		s += ": ";
		s += d.source == Source::Picked ? "your choice" : "the highest view its profile offers";
		s += " (";
		s += Trim(serial);
		s += ").";
		return s;
	}

	inline std::string PickIgnoredLine(const Pick& p, Set offered, Tier used)
	{
		std::string s = "(VR) [VR] Tier '";
		s += p.text;
		s += "' in this game's settings is not a view this game's profile offers (";
		s += Names(offered);
		s += "); using ";
		s += Name(used);
		s += ". The line is left as it is.";
		return s;
	}

	inline const char* Description(Tier t)
	{
		switch (t)
		{
			case Tier::Projection: return "The game's world drawn around you. Depth and head look.";
			case Tier::Immersive: return "A screen in front of you. Depth; your head turns the game's camera.";
			case Tier::Stereo: return "A screen in front of you with 3D depth. The game's own camera.";
			case Tier::Screen:
			case Tier::None:
			default: return "A flat screen in front of you. The game's own camera.";
		}
	}

	inline const char* DisplayLine(Tier t, bool narrow)
	{
		if (!narrow)
			return "";
		return t == Tier::Projection ? "On this display: shows part of the picture." : "On this display: fits the whole picture.";
	}

	inline std::string SwitchNote(Tier t, const Decision& d)
	{
		std::string s;
		if (TurnsHeadLook(t) && !d.head_camera_on)
			s += "No head look: Head Camera is off.";
		if (TurnsProfileStereo(t) && !d.stereo_on)
		{
			if (!s.empty())
				s += ' ';
			s += "No depth: Stereo is off.";
		}
		return s;
	}

	struct MenuRow
	{
		Tier tier = Tier::Screen;
		std::string text;
		std::string description;
		std::string display_line;
		std::string note;
		bool in_use = false;
		bool selectable = true;
	};

	inline std::vector<MenuRow> MenuRows(const Decision& d, Set offered, bool narrow = false)
	{
		std::vector<MenuRow> rows;
		if (offered == 0)
			offered = Bit(Tier::Screen);
		for (Tier t : kHighestFirst)
		{
			if (!Has(offered, t))
				continue;
			MenuRow r;
			r.tier = t;
			r.text = MenuWords(t);
			r.description = Description(t);
			r.display_line = DisplayLine(t, narrow);
			r.note = SwitchNote(t, d);
			r.in_use = (t == d.in_use);
			rows.push_back(std::move(r));
		}
		return rows;
	}

	struct EntryRow
	{
		std::string value;
		std::string summary;
	};

	inline EntryRow Entry(const Decision& d, Set offered, bool narrow)
	{
		EntryRow e;
		e.value = MenuWords(d.in_use);
		const bool screen_view = Has(offered, Tier::Immersive) || Has(offered, Tier::Stereo) || Has(offered, Tier::Screen);
		e.summary = (narrow && d.in_use == Tier::Projection && screen_view) ?
			"This display is narrow: a Screen view shows the whole picture." :
			"How this game is shown. Saved for this game.";
		return e;
	}
}
