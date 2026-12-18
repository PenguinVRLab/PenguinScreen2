// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "VRSettingsWidget.h"
#include "SettingWidgetBinder.h"
#include "SettingsWindow.h"
#include "QtHost.h"

#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/VMManager.h"
#include "pcsx2/VR/VRManager.h"
#include "pcsx2/VR/VRProfileDB.h"

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QLabel>

#include <algorithm>

VRSettingsWidget::VRSettingsWidget(SettingsWindow* settings_dialog, QWidget* parent)
	: SettingsWidget(settings_dialog, parent)
{
	SettingsInterface* sif = dialog()->getSettingsInterface();

	setupTab(m_ui, tr("Virtual Reality"));

	SettingWidgetBinder::BindWidgetToBoolSetting(sif, m_ui.enable, "VR", "Enable", false);
	if (sif)
	{
		if (Pcsx2Config::VROptions::PinFlatScreenDistance(*sif))
			sif->Save();
	}
	else
	{
		bool pinned;
		{
			auto lock = Host::GetSettingsLock();
			pinned = Pcsx2Config::VROptions::PinFlatScreenDistance(*Host::Internal::GetBaseSettingsLayer());
		}
		if (pinned)
			Host::CommitBaseSettingChanges();
	}
	SettingWidgetBinder::BindWidgetToFloatSetting(sif, m_ui.flatScreenDistance, "VR", "FlatScreenDistance", 2.0f);
	SettingWidgetBinder::BindWidgetToFloatSetting(sif, m_ui.screenDistance, "VR", "ScreenDistance", 2.0f);
	SettingWidgetBinder::BindWidgetToFloatSetting(sif, m_ui.screenHeight, "VR", "ScreenHeight", 1.4f);
	SettingWidgetBinder::BindWidgetToFloatSetting(sif, m_ui.screenArc, "VR", "ScreenArcDeg", 100.0f);
	if (sif)
	{
		connect(m_ui.screenShape, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, sif](int index) {
			if (!m_screen_shape_bound || index <= 0)
				return;
			const bool curved = (index == 2);
			Pcsx2Config::VROptions::TieHeadCameraToShape(*sif, curved ? "curved" : "flat");
			QSignalBlocker block(m_ui.headCamera);
			m_ui.headCamera->setCheckState(curved ? Qt::Checked : Qt::Unchecked);
		});
	}
	static const char* s_shape_names[] = {
		QT_TRANSLATE_NOOP("VRSettingsWidget", "Flat"), QT_TRANSLATE_NOOP("VRSettingsWidget", "Curved"), nullptr};
	static const char* s_shape_values[] = {"flat", "curved", nullptr};
	SettingWidgetBinder::BindWidgetToEnumSetting(
		sif, m_ui.screenShape, "VR", "ScreenShape", s_shape_names, s_shape_values, "flat", "VRSettingsWidget");
	if (sif)
	{
		m_ui.screenShape->setItemText(1, tr("Flat (turns head-look off)"));
		m_ui.screenShape->setItemText(2, tr("Curved (turns head-look on)"));
		const std::vector<VR::ProfileDB::Summary> rows = VR::ProfileDB::ListProfiles();
		const std::optional<size_t> bound = dialog()->getSerial().empty() ? std::nullopt :
			VR::ProfileDB::BoundSummaryRow(rows, dialog()->getSerial(), dialog()->getDiscCRC());
		if (bound.has_value() && rows[bound.value()].screen_shape.has_value())
		{
			m_ui.screenShape->setItemText(0, (rows[bound.value()].screen_shape.value() == VR::ScreenCurve::Shape::Curved) ?
				tr("Use profile setting (curved)") : tr("Use profile setting (flat)"));
		}
	}
	m_screen_shape_bound = true;
	SettingWidgetBinder::BindWidgetToBoolSetting(sif, m_ui.stereoMode, "VR", "StereoMode", true);
	SettingWidgetBinder::BindWidgetToBoolSetting(sif, m_ui.stereoUseProfile, "VR", "StereoUseProfile", true);
	SettingWidgetBinder::BindWidgetToFloatSetting(sif, m_ui.stereoSeparation, "VR", "StereoSeparation", 0.02f);
	SettingWidgetBinder::BindWidgetToFloatSetting(sif, m_ui.stereoConvergence, "VR", "StereoConvergence", 20.0f);
	SettingWidgetBinder::BindWidgetToBoolSetting(sif, m_ui.headCamera, "VR", "HeadCamera", true);
	SettingWidgetBinder::BindWidgetToBoolSetting(sif, m_ui.gameFov, "VR", "GameFov", true);

	dialog()->registerWidgetHelp(m_ui.enable, tr("Enable VR (OpenXR)"), tr("Unchecked"),
		tr("Renders the emulated display on a virtual screen inside a connected OpenXR headset. Requires the Vulkan "
		   "renderer and a running OpenXR runtime. Takes effect when the emulator restarts. The VR launcher arms VR "
		   "for you without changing this setting, so leaving it unchecked still gives you VR when you start from "
		   "the VR shortcut."));

	dialog()->registerWidgetHelp(m_ui.flatScreenDistance, tr("Flat Screen Distance"), tr("2.0 m"),
		tr("How far in front of you the flat screen is placed, in metres."));

	dialog()->registerWidgetHelp(m_ui.screenHeight, tr("Flat Screen Height"), tr("1.4 m"),
		tr("The height of the flat screen, in metres. The width follows from the game's aspect ratio."));

	dialog()->registerWidgetHelp(m_ui.screenDistance, tr("Curved Screen Distance"), tr("2.0 m"),
		tr("How far the curved screen is from you, in metres (the radius of the curve)."));

	dialog()->registerWidgetHelp(m_ui.screenShape, tr("Screen Shape"), tr("Flat"),
		tr("Flat by default. A game is curved while its head-look camera drives; otherwise this setting decides. A game's "
		   "own page overrides this one. A game's profile may set a shape, per scene (curved in play, flat in menus); "
		   "a game's own page overrides the profile, and the profile overrides this page."));

	dialog()->registerWidgetHelp(m_ui.screenArc, tr("Curved Screen Width"), tr("100°"),
		tr("How wide the curved screen is, in degrees of arc wrapping around you (height follows the aspect ratio); the "
		   "curved Distance is the curve's radius. Used only while the screen is curved (Screen Shape decides that); a "
		   "width under 5° is drawn 5° wide. Requires runtime support (falls back to the flat screen otherwise). Takes "
		   "effect immediately."));

	dialog()->registerWidgetHelp(m_ui.stereoMode, tr("Enable Stereoscopic 3D"), tr("Checked"),
		tr("Renders the game with per-eye depth on the virtual screen, like a 3D movie. The right values for Separation "
		   "and Convergence vary per game; wrong values cause eye strain or double vision. Takes effect immediately."));

	dialog()->registerWidgetHelp(m_ui.stereoUseProfile, tr("Use Per-Game Profile When Available"), tr("Checked"),
		tr("Applies the separation/convergence from the bundled per-game VR profile when one exists for the running game, "
		   "ignoring the values below. Uncheck to tune the values below live."));

	dialog()->registerWidgetHelp(m_ui.stereoSeparation, tr("Separation"), tr("0.02"),
		tr("How far apart the two eyes' views are. Larger values deepen the 3D effect but increase eye strain."));

	dialog()->registerWidgetHelp(m_ui.stereoConvergence, tr("Convergence"), tr("20.00"),
		tr("The depth at which objects appear AT the screen. Objects nearer pop out; objects farther sink in. The useful "
		   "range varies enormously between games (from below 1 to over 100)."));

	dialog()->registerWidgetHelp(m_ui.headCamera, tr("Head-Tracked Camera"), tr("Checked"),
		tr("Drives the game's own camera with your head movement, by writing the head pose into the game's memory each "
		   "frame. Requires a per-game immersive profile with verified camera addresses; does nothing for games without "
		   "one. Takes effect immediately."));

	dialog()->registerWidgetHelp(m_ui.gameFov, tr("Game Field of View"), tr("Checked"),
		tr("Sets how wide the game itself draws, per view, so a turn of your head shows more of the world at its true "
		   "size instead of the edge of a picture. Requires a per-game profile with a measured field-of-view block; "
		   "does nothing for games without one. The game's own value is given back when you leave a view, and when "
		   "this is switched off. Takes effect immediately."));

	static const char* s_headset_audio_names[] = {
		QT_TRANSLATE_NOOP("VRSettingsWidget", "PC and Headset"),
		QT_TRANSLATE_NOOP("VRSettingsWidget", "PC Only"),
		QT_TRANSLATE_NOOP("VRSettingsWidget", "Headset Only"), nullptr};
	static const char* s_headset_audio_values[] = {"both", "pc", "headset", nullptr};
	SettingWidgetBinder::BindWidgetToEnumSetting(sif, m_ui.headsetAudio, "VR", "HeadsetAudio", s_headset_audio_names,
		s_headset_audio_values, "both", "VRSettingsWidget");
	if (dialog()->isPerGameSettings())
		m_ui.headsetAudio->setEnabled(false);
	dialog()->registerWidgetHelp(m_ui.headsetAudio, tr("Game Sound"), tr("PC and Headset"),
		tr("Where the game's sound plays when you start it from the VR launcher: from the PC's usual output and the "
		   "headset at the same time, from the PC only, or from the headset only (the PC plays it while no headset "
		   "is connected). The desktop's own output setting is never changed. Takes effect the next time you start "
		   "a game from the VR launcher. This is a global setting."));

	SettingWidgetBinder::BindWidgetToBoolSetting(sif, m_ui.perPlayerSound, "VR", "PerPlayerSound", false);
	dialog()->registerWidgetHelp(m_ui.perPlayerSound, tr("Per-Player Sound"), tr("Unchecked"),
		tr("For one game played by several people in VR (started from the VR launcher with --vr-seat-audio): each "
		   "player's headset gets that player's own sound of the game where the game's VR profile supports it, while "
		   "the PC plays the whole game. Off, every headset hears the whole game. Takes effect "
		   "the next time the game starts."));

	dialog()->registerWidgetHelp(m_ui.profileBrowser, tr("Per-Game Profiles"), tr("N/A"),
		tr("Browses the profiles bundled in vr-profiles.yaml. Profiles apply automatically to the matching game — this "
		   "list is informational, showing each game's tuned values and capabilities."));

	populateProfileBrowser();
	connect(m_ui.profileBrowser, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		&VRSettingsWidget::updateProfileDetails);

	updateTuningFields();
	connect(m_ui.stereoUseProfile, &QCheckBox::toggled, this, [this](bool) { updateTuningFields(); });

	m_status_banner = new QLabel(this);
	m_status_banner->setWordWrap(true);
	m_status_banner->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_ui.verticalLayout->insertWidget(0, m_status_banner);
	updateVRStatusBanner();
	connect(m_ui.enable, &QCheckBox::toggled, this, [this](bool) { updateVRStatusBanner(); });
}

void VRSettingsWidget::updateVRStatusBanner()
{
	if (!m_status_banner)
		return;

	QString text;
	QString accent;
	switch (VR::GetSessionStatus())
	{
		case VR::SessionStatus::Active:
			m_status_banner->hide();
			return;

		case VR::SessionStatus::DisabledInConfig:
			text = tr("VR is turned off. Enable it below, then start the emulator with the VR launch script "
					  "to play in the headset.");
			accent = QStringLiteral("#3a3f4b");
			break;

		case VR::SessionStatus::NotLaunchedForVR:
			text = tr("VR is enabled, but this session was launched WITHOUT the VR runtime, so it is running "
					  "flat on your monitor. To use the headset, close the emulator and relaunch it with the VR "
					  "launch script (launch-vr-session.sh). The settings below still apply to the next VR launch.");
			accent = QStringLiteral("#7a4a00");
			break;

		case VR::SessionStatus::Inactive:
			text = tr("Launched for VR — the headset view initializes when a game boots. Keep the headset "
					  "connected and awake; if it stays flat, reconnect it and relaunch.");
			accent = QStringLiteral("#2f4a5a");
			break;
	}

	m_status_banner->setText(text);
	m_status_banner->setStyleSheet(
		QStringLiteral("QLabel { background-color: %1; color: #f0f0f0; padding: 8px; border-radius: 4px; }")
			.arg(accent));
	m_status_banner->show();
}

void VRSettingsWidget::updateTuningFields()
{
	const bool use_profile = m_ui.stereoUseProfile->isChecked();
	const bool profile_in_charge = use_profile && m_running_profile_stereo.has_value();

	m_ui.stereoSeparation->setEnabled(!use_profile);
	m_ui.stereoConvergence->setEnabled(!use_profile);
	m_ui.stereoSeparationLabel->setEnabled(!use_profile);
	m_ui.stereoConvergenceLabel->setEnabled(!use_profile);

	const QSignalBlocker sep_blocker(m_ui.stereoSeparation);
	const QSignalBlocker conv_blocker(m_ui.stereoConvergence);
	if (profile_in_charge)
	{
		m_ui.stereoSeparation->setValue(m_running_profile_stereo->first);
		m_ui.stereoConvergence->setValue(m_running_profile_stereo->second);
	}
	else
	{
		m_ui.stereoSeparation->setValue(
			dialog()->getEffectiveFloatValue("VR", "StereoSeparation", 0.02f));
		m_ui.stereoConvergence->setValue(
			dialog()->getEffectiveFloatValue("VR", "StereoConvergence", 20.0f));
	}
}

void VRSettingsWidget::populateProfileBrowser()
{
	m_profiles = VR::ProfileDB::ListProfiles();

	QSignalBlocker blocker(m_ui.profileBrowser);
	m_ui.profileBrowser->clear();

	const std::string running_serial = VMManager::GetDiscSerial();
	const u32 running_crc = VMManager::GetDiscCRC();
	for (const VR::ProfileDB::Summary& p : m_profiles)
	{
		QStringList caps;
		if (p.has_stereo)
			caps << tr("stereo");
		if (p.has_camera)
			caps << tr("head camera");
		const QString label = QStringLiteral("%1 — %2 [%3]")
								  .arg(QString::fromStdString(p.serial),
									  p.name.empty() ? tr("(unnamed)") : QString::fromStdString(p.name),
									  caps.isEmpty() ? tr("none") : caps.join(QStringLiteral(", ")));
		m_ui.profileBrowser->addItem(label);
	}

	if (m_ui.profileBrowser->count() == 0)
	{
		m_ui.profileBrowser->addItem(tr("(no profiles found)"));
		m_ui.profileBrowser->setEnabled(false);
	}

	const std::optional<size_t> bound =
		running_serial.empty() ? std::nullopt : VR::ProfileDB::BoundSummaryRow(m_profiles, running_serial, running_crc);

	if (running_serial.empty())
	{
		m_ui.profileStatus->setText(tr("No game is running."));
	}
	else if (bound.has_value())
	{
		m_ui.profileBrowser->setCurrentIndex(static_cast<int>(bound.value()));
		const VR::ProfileDB::Summary& match = m_profiles[bound.value()];
		if (match.has_stereo)
			m_running_profile_stereo = std::make_pair(match.separation, match.convergence);
		m_ui.profileStatus->setText(
			tr("Running game %1: profile FOUND — it applies automatically while \"Use Per-Game Profile\" is checked. File: %2")
				.arg(QString::fromStdString(running_serial))
				.arg(match.source_path.empty() ? tr("(built in)") : QString::fromStdString(match.source_path)));
	}
	else
	{
		QStringList other_crcs;
		int first_row = -1;
		for (size_t i = 0; i < m_profiles.size(); i++)
		{
			const VR::ProfileDB::Summary& p = m_profiles[i];
			if (QString::fromStdString(p.serial).compare(QString::fromStdString(running_serial), Qt::CaseInsensitive) != 0)
				continue;
			if (first_row < 0)
				first_row = static_cast<int>(i);
			for (const u32 c : p.crcs)
				other_crcs << QStringLiteral("%1").arg(c, 8, 16, QLatin1Char('0')).toUpper();
		}
		if (first_row >= 0)
		{
			m_ui.profileBrowser->setCurrentIndex(first_row);
			m_ui.profileStatus->setText(
				tr("Running game %1 (CRC %2): a profile exists for another build of this game (CRC %3), so it does NOT "
				   "apply to this disc. The Separation/Convergence values above apply.")
					.arg(QString::fromStdString(running_serial))
					.arg(QStringLiteral("%1").arg(running_crc, 8, 16, QLatin1Char('0')).toUpper())
					.arg(other_crcs.isEmpty() ? tr("none listed") : other_crcs.join(QStringLiteral(", "))));
		}
		else
		{
			m_ui.profileStatus->setText(
				tr("Running game %1: no bundled profile — the Separation/Convergence values above apply.")
					.arg(QString::fromStdString(running_serial)));
		}
	}

	updateProfileDetails(m_ui.profileBrowser->currentIndex());
	updateTuningFields();
}

void VRSettingsWidget::updateProfileDetails(int index)
{
	if (index < 0 || static_cast<size_t>(index) >= m_profiles.size())
	{
		m_ui.profileDetails->setText(QStringLiteral("-"));
		return;
	}

	const VR::ProfileDB::Summary& p = m_profiles[static_cast<size_t>(index)];
	QString text;
	if (p.has_stereo)
		text = tr("Stereo: separation %1, convergence %2.").arg(p.separation, 0, 'f', 3).arg(p.convergence, 0, 'f', 2);
	else
		text = tr("No stereo tuning in this profile.");
	if (p.has_camera)
		text += tr(" Head-tracked camera: available.");
	m_ui.profileDetails->setText(text);
}

VRSettingsWidget::~VRSettingsWidget() = default;

#include "moc_VRSettingsWidget.cpp"
