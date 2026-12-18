// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "usb-pad.h"
#include "lg/lg_ff.h"

#include "common/Console.h"

#include <bit>

namespace usb_pad
{

	static void SetConstantForce(FFDevice* ffdev, int force)
	{

		int level = ff_lg_u8_to_s16(force);
		ffdev->SetConstantForce(level);
	}

	static void SetSpringForce(FFDevice* ffdev, const spring& force, int caps)
	{
		parsed_ff_data ff;

		ff.u.condition.left_saturation = ff_lg_u8_to_u16(force.clip);
		ff.u.condition.right_saturation = ff_lg_u8_to_u16(force.clip);
		ff.u.condition.left_coeff = ff_lg_get_condition_coef(caps, force.k1, force.s1);
		ff.u.condition.right_coeff = ff_lg_get_condition_coef(caps, force.k2, force.s2);

		if (caps & FF_LG_CAPS_HIGH_RES_DEADBAND)
		{
			uint16_t d2 = ff_lg_get_spring_deadband(caps, force.dead2, (force.s2 >> 1) & 0x7);
			uint16_t d1 = ff_lg_get_spring_deadband(caps, force.dead1, (force.s1 >> 1) & 0x7);
			ff.u.condition.center = ff_lg_u16_to_s16((d1 + d2) / 2);
			ff.u.condition.deadband = d2 - d1;
		}
		else
		{
			ff.u.condition.center = ff_lg_u8_to_s16((force.dead1 + force.dead2) / 2);
			ff.u.condition.deadband = ff_lg_u8_to_u16(force.dead2 - force.dead1);
		}

		ffdev->SetSpringForce(ff);
	}

	static void SetDamperForce(FFDevice* ffdev, const damper& force, int caps)
	{
		parsed_ff_data ff;

		ff.u.condition.left_saturation = ff_lg_get_damper_clip(caps, force.clip);
		ff.u.condition.right_saturation = ff_lg_get_damper_clip(caps, force.clip);
		ff.u.condition.left_coeff =
			ff_lg_get_condition_coef(caps, force.k1, force.s1);
		ff.u.condition.right_coeff =
			ff_lg_get_condition_coef(caps, force.k2, force.s2);
		ff.u.condition.center = 0;
		ff.u.condition.deadband = 0;

		ffdev->SetDamperForce(ff);
	}

	static void SetFrictionForce(FFDevice* ffdev, const friction& frict)
	{
		parsed_ff_data ff;

		ff.u.condition.center = 0;
		ff.u.condition.deadband = 0;
		int s1 = frict.s1 & 1 ? -1 : 1;
		int s2 = frict.s2 & 1 ? -1 : 1;

		ff.u.condition.left_coeff = frict.k1 * 0x7FFF / 255 * s1;
		ff.u.condition.right_coeff = frict.k2 * 0x7FFF / 255 * s2;

		ff.u.condition.left_saturation = ff_lg_u8_to_u16(frict.clip);
		ff.u.condition.right_saturation = ff.u.condition.left_saturation;

		ffdev->SetFrictionForce(ff);
	}

	static int SetAutoCenter(FFDevice* ffdev, const autocenter& effect)
	{
		DevCon.WriteLn("%s: k1 %d k2 %d clip %d\n", __func__, effect.k1, effect.k2, effect.clip);
		const int value = (effect.k1 * effect.clip / 255) * 100 / 255;
		ffdev->SetAutoCenter(value);
		return value;
	}

	namespace
	{
		struct NoFFDevice final : FFDevice
		{
			void SetConstantForce(int) override {}
			void SetSpringForce(const parsed_ff_data&) override {}
			void SetDamperForce(const parsed_ff_data&) override {}
			void SetFrictionForce(const parsed_ff_data&) override {}
			void SetAutoCenter(int) override {}
			void DisableForce(EffectID) override {}
		};
	}

	static constexpr int KEPT_NONE = -1;
	static constexpr int KEPT_AUTOCENTER = -2;

	static int KeptEffectOf(uint8_t type)
	{
		switch (type)
		{
			case FTYPE_CONSTANT:
			case FTYPE_VARIABLE:
				return EFF_CONSTANT;
			case FTYPE_SPRING:
			case FTYPE_HIGH_RESOLUTION_SPRING:
				return EFF_SPRING;
			case FTYPE_DAMPER:
			case FTYPE_HIGH_RESOLUTION_DAMPER:
				return EFF_DAMPER;
			case FTYPE_FRICTION:
				return EFF_FRICTION;
			case FTYPE_AUTO_CENTER_SPRING:
				return KEPT_AUTOCENTER;
			default:
				return KEPT_NONE;
		}
	}

	static_assert(EFF_CONSTANT == 0 && EFF_SPRING == 1 && EFF_DAMPER == 2 && EFF_FRICTION == 3);

	static bool IsKept(const ff_state& state, int effect)
	{
		const ff_data& kept = state.slot_ffdata[effect];
		return (kept.cmdslot & 0x0F) == CMD_DOWNLOAD_AND_PLAY && KeptEffectOf(kept.type) == effect;
	}

	static void ForgetKept(ff_state& state, int effect)
	{
		if (effect == KEPT_AUTOCENTER)
			state.kept_autocenter = 0;
		else if (effect >= EFF_CONSTANT && effect <= EFF_FRICTION)
			state.slot_ffdata[effect] = {};
	}

	static void ForgetSlot(ff_state& state, int slot)
	{
		for (int e = EFF_CONSTANT; e <= EFF_FRICTION; e++)
		{
			if (IsKept(state, e) && (state.slot_ffdata[e].cmdslot & (0x10 << slot)))
				state.slot_ffdata[e] = {};
		}
	}

	static void Keep(ff_state& state, const ff_data& played)
	{
		const int effect = KeptEffectOf(played.type);
		if (effect >= EFF_CONSTANT && effect <= EFF_FRICTION)
			state.slot_ffdata[effect] = played;
	}

	void PadState::ReplayFFEffects()
	{
		m_ff_replay_pending = false;
		if (!mFFdev)
			return;

		const bool hires = (type == WT_DRIVING_FORCE_PRO || type == WT_DRIVING_FORCE_PRO_1102);
		const ff_state before = mFFstate;
		for (int e = EFF_CONSTANT; e <= EFF_FRICTION; e++)
		{
			if (!IsKept(before, e))
				continue;
			ParseFFData(&before.slot_ffdata[e], hires);
		}
		if (before.kept_autocenter)
		{
			mFFdev->SetAutoCenter(before.kept_autocenter);
			m_ff_autocenter_sent = true;
		}
		mFFstate = before;
	}

	void PadState::RunPendingFFReplay()
	{
		if (m_ff_replay_pending)
			ReplayFFEffects();
	}

	void PadState::ParseFFData(const ff_data* ffdata, bool isDFP)
	{
		static NoFFDevice no_device;
		FFDevice* const ffdev = mFFdev ? mFFdev.get() : &no_device;
#if defined(PCSX2_DEVBUILD) || defined(_DEBUG)
		DevCon.WriteLn("FFB %02X, %02X, %02X, %02X : %02X, %02X, %02X, %02X",
			ffdata->cmdslot, ffdata->type, ffdata->u.params[0], ffdata->u.params[1],
			ffdata->u.params[2], ffdata->u.params[3], ffdata->u.params[4], ffdata->padd0);
#endif
		if (ffdata->cmdslot != CMD_EXTENDED_CMD)
		{
			uint8_t slots = (ffdata->cmdslot & 0xF0) >> 4;
			uint8_t cmd = ffdata->cmdslot & 0x0F;

			switch (cmd)
			{
				case CMD_DOWNLOAD:
					for (int i = 0; i < 4; i++)
					{
						if (slots & (1 << i))
							mFFstate.slot_type[i] = ffdata->type;
					}
					break;
				case CMD_DOWNLOAD_AND_PLAY:
				{
					for (int i = 0; i < 4; i++)
					{
						if (slots & (1 << i))
						{
							mFFstate.slot_type[i] = ffdata->type;
							if (ffdata->type == FTYPE_CONSTANT)
								mFFstate.slot_force[i] = ffdata->u.params[i];
						}
					}

					static int warned = 0;
					int caps = 0;
					bool played = false;
					switch (ffdata->type)
					{
						case FTYPE_CONSTANT:
							if (slots == 0xF)
							{
								int force = 0;
								for (int i = 0; i < 4; i++)
								{
									int t = (int)ffdata->u.params[i];
									if (t < 128)
										t++;
									force = (std::min)((std::max)(force + t - 128, -128), 127);
								}
								SetConstantForce(ffdev, 128 + force);
								played = true;
							}
							else
							{
								for (int i = 0; i < 4; i++)
								{
									if (slots == (1 << i))
									{
										SetConstantForce(ffdev, ffdata->u.params[i]);
										played = true;
									}
								}
							}
							break;
						case FTYPE_SPRING:
							SetSpringForce(ffdev, ffdata->u.spring, isDFP ? 0 : FF_LG_CAPS_OLD_LOW_RES_COEF);
							played = true;
							break;
						case FTYPE_HIGH_RESOLUTION_SPRING:
							SetSpringForce(ffdev, ffdata->u.spring, FF_LG_CAPS_HIGH_RES_COEF | FF_LG_CAPS_HIGH_RES_DEADBAND);
							played = true;
							break;
						case FTYPE_VARIABLE:
							if (slots & (1 << 0))
							{
								if (ffdata->u.variable.t1 && ffdata->u.variable.s1)
								{
									if (warned == 0)
									{
										DevCon.WriteLn("variable force cannot be converted to constant force (l1=%hhu, t1=%hhu, s1=%hhu, d1=%hhu\n",
											ffdata->u.variable.l1, ffdata->u.variable.t1, ffdata->u.variable.s1, ffdata->u.variable.d1);
										warned = 1;
									}
								}
								else
								{
									SetConstantForce(ffdev, ffdata->u.variable.l1);
									played = true;
								}
							}
							else if (slots & (1 << 2))
							{
								if (ffdata->u.variable.t2 && ffdata->u.variable.s2)
								{
									if (warned == 0)
									{
										DevCon.WriteLn("variable force cannot be converted to constant force (l2=%hhu, t2=%hhu, s2=%hhu, d2=%hhu\n",
											ffdata->u.variable.l2, ffdata->u.variable.t2, ffdata->u.variable.s2, ffdata->u.variable.d2);
										warned = 1;
									}
								}
								else
								{
									SetConstantForce(ffdev, ffdata->u.variable.l2);
									played = true;
								}
							}
							break;
						case FTYPE_FRICTION:
							SetFrictionForce(ffdev, ffdata->u.friction);
							played = true;
							break;
						case FTYPE_DAMPER:
							SetDamperForce(ffdev, ffdata->u.damper, 0);
							played = true;
							break;
						case FTYPE_HIGH_RESOLUTION_DAMPER:
							caps = FF_LG_CAPS_HIGH_RES_COEF;
							if (isDFP)
								caps |= FF_LG_CAPS_DAMPER_CLIP;
							SetDamperForce(ffdev, ffdata->u.damper, caps);
							played = true;
							break;
						case FTYPE_AUTO_CENTER_SPRING:
							mFFstate.kept_autocenter = static_cast<uint8_t>(SetAutoCenter(ffdev, ffdata->u.autocenter));
							m_ff_autocenter_sent = m_ff_autocenter_sent || mFFdev;
							played = true;
							break;
						default:
							DevCon.WriteLn("CMD_DOWNLOAD_AND_PLAY: unhandled force type 0x%02X in slots 0x%02X\n", ffdata->type, slots);
							break;
					}
					if (played)
						Keep(mFFstate, *ffdata);
				}
				break;
				case CMD_STOP:
				{
					for (int i = 0; i < 4; i++)
					{
						if (slots & (1 << i))
						{
							switch (mFFstate.slot_type[i])
							{
								case FTYPE_CONSTANT:
									ffdev->DisableForce(EFF_CONSTANT);
									break;
								case FTYPE_VARIABLE:
									ffdev->DisableForce(EFF_CONSTANT);
									break;
								case FTYPE_SPRING:
								case FTYPE_HIGH_RESOLUTION_SPRING:
									ffdev->DisableForce(EFF_SPRING);
									break;
								case FTYPE_AUTO_CENTER_SPRING:
									ffdev->SetAutoCenter(0);
									break;
								case FTYPE_FRICTION:
									ffdev->DisableForce(EFF_FRICTION);
									break;
								case FTYPE_DAMPER:
								case FTYPE_HIGH_RESOLUTION_DAMPER:
									ffdev->DisableForce(EFF_DAMPER);
									break;
								default:
									DevCon.WriteLn("CMD_STOP: unhandled force type 0x%02X in slot 0x%02X\n", ffdata->type, slots);
									break;
							}
							const int effect = KeptEffectOf(mFFstate.slot_type[i]);
							if (effect == KEPT_NONE)
								ForgetSlot(mFFstate, i);
							else
								ForgetKept(mFFstate, effect);
						}
					}
				}
				break;
				case CMD_DEFAULT_SPRING_ON:
					DevCon.WriteLn("CMD_DEFAULT_SPRING_ON: unhandled cmd\n");
					break;
				case CMD_DEFAULT_SPRING_OFF:
				{
					if (slots == 0x0F)
					{
						SetConstantForce(ffdev, 127);
						ForgetKept(mFFstate, EFF_CONSTANT);
					}
					else
					{
						DevCon.WriteLn("CMD_DEFAULT_SPRING_OFF: unhandled slots 0x%02X\n", slots);
					}
				}
				break;
				case CMD_NORMAL_MODE:
					DevCon.WriteLn("CMD_NORMAL_MODE: unhandled cmd\n");
					break;
				case CMD_SET_LED:
					DevCon.WriteLn("CMD_SET_LED: unhandled cmd\n");
					break;
				case CMD_RAW_MODE:
					DevCon.WriteLn("CMD_RAW_MODE: unhandled cmd\n");
					break;
				case CMD_SET_DEFAULT_SPRING:
					DevCon.WriteLn("CMD_SET_DEFAULT_SPRING: unhandled cmd\n");
					break;
				case CMD_SET_DEAD_BAND:
					DevCon.WriteLn("CMD_SET_DEAD_BAND: unhandled cmd\n");
					break;
			}
		}
		else
		{
			if (ffdata->type == EXT_CMD_WHEEL_RANGE_900_DEGREES)
			{
			}
			if (ffdata->type == EXT_CMD_WHEEL_RANGE_200_DEGREES)
			{
			}
			DevCon.WriteLn("CMD_EXTENDED: unhandled cmd 0x%02X%02X%02X\n",
				ffdata->type, ffdata->u.params[0], ffdata->u.params[1]);
		}
	}

}
