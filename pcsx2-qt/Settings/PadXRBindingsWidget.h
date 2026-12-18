// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "SettingsWidget.h"

#include "pcsx2/VR/PadXRBindings.h"
#include "pcsx2/VR/PadXRSettingsModel.h"

#include <array>
#include <vector>

class QCheckBox;
class QComboBox;
class QGridLayout;
class QLabel;
class QShowEvent;
class QVBoxLayout;

class PadXRBindingsWidget : public SettingsWidget
{
	Q_OBJECT

public:
	PadXRBindingsWidget(SettingsWindow* settings_dialog, QWidget* parent);
	~PadXRBindingsWidget();

protected:
	void showEvent(QShowEvent* event) override;

private:
	struct Row
	{
		int action;
		int hand;
		QComboBox* first;
		QComboBox* second;
	};

	const char* currentProfile() const;
	void loadFromSettings();
	void saveToSettings();
	void rebuildRows();
	void onRowChanged(const Row& row);
	void resetToDefaults();
	void refreshPadMotion();

	void buildRemap(QWidget* contents, QVBoxLayout* layout);
	void loadRemap();
	void onRemapChanged(int input);
	void saveRemap();
	void resetRemap();

	bool m_per_game = false;
	VR::PadXR::Motion::PadMap m_remap_map = VR::PadXR::Motion::DefaultPadMap();
	VR::PadXR::Motion::PadMap m_remap_below = VR::PadXR::Motion::DefaultPadMap();
	std::array<QComboBox*, VR::PadXR::Motion::kMapInputCount> m_remap{};
	QLabel* m_remap_status = nullptr;

	VR::PadXRBindings::Model m_model;
	QWidget* m_contents = nullptr;
	QComboBox* m_profile = nullptr;
	QGridLayout* m_grid = nullptr;
	QLabel* m_status = nullptr;
	QCheckBox* m_pad_motion = nullptr;
	QLabel* m_pad_motion_hint = nullptr;
	QLabel* m_map = nullptr;
	QComboBox* m_gamepad_turn = nullptr;
	QComboBox* m_snap_angle = nullptr;
	QLabel* m_turn_hint = nullptr;
	std::vector<Row> m_rows;
	bool m_updating = false;
};
