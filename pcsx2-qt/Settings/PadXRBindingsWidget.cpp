// SPDX-FileCopyrightText: 2026 Patrick Carey <patrickfcarey@gmail.com>
// SPDX-License-Identifier: GPL-3.0+

#include "PadXRBindingsWidget.h"
#include "QtHost.h"
#include "SettingsWindow.h"

#include "pcsx2/Host.h"
#include "common/SettingsInterface.h"
#include "pcsx2/VR/PadXR.h"
#include "pcsx2/VR/PadXRActions.h"

#include <QtGui/QShowEvent>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>

namespace PA = VR::PadXRActions;
namespace PB = VR::PadXRBindings;
namespace PS = VR::PadXRSettings;
namespace PM = VR::PadXRBindings::PadMotionMap;
namespace MO = VR::PadXR::Motion;

PadXRBindingsWidget::PadXRBindingsWidget(SettingsWindow* settings_dialog, QWidget* parent)
	: SettingsWidget(settings_dialog, parent)
{
	QWidget* contents = m_contents = new QWidget(this);
	QVBoxLayout* layout = new QVBoxLayout(contents);

	m_per_game = dialog()->isPerGameSettings();
	if (m_per_game)
	{
		layout->addWidget(new QLabel(tr("<b>VR controllers as the game pad: this game's map</b>"), contents));
		buildRemap(contents, layout);
		layout->addStretch(1);
		addTab(tr("VR Controller Map"), contents);
		loadRemap();
		return;
	}

	QLabel* intro = new QLabel(tr("PadXR's own controls in the headset: the menu button (hold it to recentre), menu "
								  "select, back, navigate and push to talk. They never reach the game. Changes apply the "
								  "next time a VR session starts."),
		contents);
	intro->setWordWrap(true);
	layout->addWidget(intro);

	layout->addWidget(new QLabel(tr("<b>VR controllers as the game pad</b>"), contents));
	m_pad_motion = new QCheckBox(QString::fromStdString(PS::SwitchTitle()), contents);
	layout->addWidget(m_pad_motion);
	m_pad_motion_hint = new QLabel(contents);
	m_pad_motion_hint->setWordWrap(true);
	layout->addWidget(m_pad_motion_hint);
	m_map = new QLabel(contents);
	m_map->setTextFormat(Qt::RichText);
	m_map->setWordWrap(true);
	layout->addWidget(m_map);
	buildRemap(contents, layout);

	layout->addSpacing(12);
	layout->addWidget(new QLabel(tr("<b>Snap turn</b>"), contents));
	QGridLayout* turn = new QGridLayout();
	turn->addWidget(new QLabel(QString::fromStdString(PS::GamepadTurnLabel() + ":"), contents), 0, 0);
	m_gamepad_turn = new QComboBox(contents);
	for (const auto pad : VR::PadXR::SnapTurn::kPadTurnChoices)
		m_gamepad_turn->addItem(QString::fromStdString(PS::GamepadTurnName(pad)), static_cast<int>(pad));
	turn->addWidget(m_gamepad_turn, 0, 1);
	turn->addWidget(new QLabel(QString::fromStdString(PS::SnapAngleLabel() + ":"), contents), 1, 0);
	m_snap_angle = new QComboBox(contents);
	for (const int deg : VR::PadXR::SnapTurn::kAngleChoices)
		m_snap_angle->addItem(QString::fromStdString(PS::SnapAngleName(deg)), deg);
	turn->addWidget(m_snap_angle, 1, 1);
	turn->setColumnStretch(2, 1);
	layout->addLayout(turn);
	m_turn_hint = new QLabel(QString::fromStdString(PS::TurnHint()), contents);
	m_turn_hint->setWordWrap(true);
	layout->addWidget(m_turn_hint);
	layout->addSpacing(12);
	layout->addWidget(new QLabel(tr("<b>PadXR's own controls</b>"), contents));

	QHBoxLayout* top = new QHBoxLayout();
	top->addWidget(new QLabel(tr("Controller:"), contents));
	m_profile = new QComboBox(contents);
	for (const PB::ProfileInfo& p : PB::Profiles())
		m_profile->addItem(QString::fromUtf8(p.title), QString::fromUtf8(p.path));
	top->addWidget(m_profile, 1);
	QPushButton* reset = new QPushButton(tr("Reset to Defaults"), contents);
	top->addWidget(reset);
	layout->addLayout(top);

	m_grid = new QGridLayout();
	layout->addLayout(m_grid);

	m_status = new QLabel(contents);
	m_status->setWordWrap(true);
	layout->addWidget(m_status);
	layout->addStretch(1);

	addTab(tr("PadXR Bindings"), contents);

	loadFromSettings();
	rebuildRows();
	loadRemap();
	refreshPadMotion();

	connect(m_pad_motion, &QCheckBox::toggled, this, [this](bool on) {
		if (m_updating)
			return;
		PS::WritePadMotion([](const char* section, const char* key, bool value) { Host::SetBaseBoolSettingValue(section, key, value); }, on);
		Host::CommitBaseSettingChanges();
		g_emu_thread->applySettings();
		refreshPadMotion();
	});

	connect(m_gamepad_turn, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
		if (m_updating)
			return;
		PS::WriteGamepadTurn([](const char* section, const char* key, const char* value) { Host::SetBaseStringSettingValue(section, key, value); },
			static_cast<VR::PadXR::SnapTurn::PadTurn>(m_gamepad_turn->currentData().toInt()));
		Host::CommitBaseSettingChanges();
		g_emu_thread->applySettings();
	});
	connect(m_snap_angle, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
		if (m_updating)
			return;
		PS::WriteSnapDegrees([](const char* section, const char* key, int value) { Host::SetBaseIntSettingValue(section, key, value); },
			m_snap_angle->currentData().toInt());
		Host::CommitBaseSettingChanges();
		g_emu_thread->applySettings();
	});

	connect(m_profile, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { rebuildRows(); });
	connect(reset, &QPushButton::clicked, this, &PadXRBindingsWidget::resetToDefaults);
}

PadXRBindingsWidget::~PadXRBindingsWidget() = default;

void PadXRBindingsWidget::showEvent(QShowEvent* event)
{
	SettingsWidget::showEvent(event);
	if (m_per_game)
	{
		loadRemap();
		return;
	}
	refreshPadMotion();
}

void PadXRBindingsWidget::refreshPadMotion()
{
	if (m_per_game)
		return;
	const bool on = PS::ReadPadMotion([](const char* section, const char* key, bool def) { return Host::GetBaseBoolSettingValue(section, key, def); });
	const bool was_updating = m_updating;
	m_updating = true;
	m_pad_motion->setChecked(on);
	m_updating = was_updating;
	m_pad_motion_hint->setText(QString::fromStdString(PS::SwitchHint(PS::PadMotionApplies())));

	{
		const auto pad = PS::ReadGamepadTurn([](const char* section, const char* key, const char* def) { return Host::GetBaseStringSettingValue(section, key, def); });
		const int deg = PS::ReadSnapDegrees([](const char* section, const char* key, int def) { return Host::GetBaseIntSettingValue(section, key, def); });
		const bool was = m_updating;
		m_updating = true;
		m_gamepad_turn->setCurrentIndex(std::max(0, m_gamepad_turn->findData(static_cast<int>(pad))));
		m_snap_angle->setCurrentIndex(std::max(0, m_snap_angle->findData(deg)));
		m_updating = was;
	}

	const PS::MapView view = PS::BuildMapView(QtHost::IsVMValid(), VR::PadXR::CurrentSeatMap(), on, m_remap_map);
	QString html = QStringLiteral("<p>%1</p>").arg(QString::fromStdString(view.intro).toHtmlEscaped());
	for (const PS::SeatView& seat : view.seats)
	{
		html += QStringLiteral("<p><b>%1</b></p><table cellspacing=\"4\">").arg(QString::fromStdString(seat.heading).toHtmlEscaped());
		for (const PS::MapLine& line : seat.lines)
		{
			html += QStringLiteral("<tr><td>%1</td><td>&rarr;</td><td><b>%2</b></td><td><i>%3</i></td></tr>")
						.arg(QString::fromStdString(line.input).toHtmlEscaped(), QString::fromStdString(line.button).toHtmlEscaped(),
							QString::fromStdString(line.note).toHtmlEscaped());
		}
		html += QStringLiteral("</table>");
	}
	m_map->setText(html);
}

const char* PadXRBindingsWidget::currentProfile() const
{
	const int i = m_profile->currentIndex();
	const auto& profiles = PB::Profiles();
	return (i >= 0 && i < static_cast<int>(profiles.size())) ? profiles[i].path : profiles.front().path;
}

void PadXRBindingsWidget::loadFromSettings()
{
	const PB::LoadReport report = m_model.Load([](const std::string& key) -> std::optional<std::string> {
		std::string v = Host::GetBaseStringSettingValue(PB::kSettingsSection, key.c_str(), "");
		if (v.empty())
			return std::nullopt;
		return v;
	});
	if (!report.rejected.empty())
		m_status->setText(tr("%n saved binding(s) were not valid and the default is used instead.", "",
			static_cast<int>(report.rejected.size())));
}

void PadXRBindingsWidget::saveToSettings()
{
	m_model.Save([](const std::string& key, const std::optional<std::string>& value) {
		if (value)
			Host::SetBaseStringSettingValue(PB::kSettingsSection, key.c_str(), value->c_str());
		else
			Host::RemoveBaseSettingValue(PB::kSettingsSection, key.c_str());
	});
	Host::CommitBaseSettingChanges();
	g_emu_thread->applySettings();
}

void PadXRBindingsWidget::rebuildRows()
{
	m_updating = true;
	while (QLayoutItem* item = m_grid->takeAt(0))
	{
		if (QWidget* w = item->widget())
		{
			w->hide();
			w->deleteLater();
		}
		delete item;
	}
	m_rows.clear();

	QWidget* owner = m_contents;
	m_grid->addWidget(new QLabel(tr("<b>Action</b>"), owner), 0, 0);
	m_grid->addWidget(new QLabel(tr("<b>Hand</b>"), owner), 0, 1);
	m_grid->addWidget(new QLabel(tr("<b>Input</b>"), owner), 0, 2);
	m_grid->addWidget(new QLabel(tr("<b>Also</b>"), owner), 0, 3);

	const char* profile = currentProfile();
	int r = 1;
	for (int a = 0; a < PA::ActionCount; a++)
	{
		for (int h = 0; h < 2; h++)
		{
			const std::vector<std::string> choices = m_model.Choices(profile, a, h);
			const std::vector<std::string>& current = m_model.Paths(profile, a, h);
			Row row{a, h, new QComboBox(owner), new QComboBox(owner)};
			for (QComboBox* box : {row.first, row.second})
			{
				box->addItem(tr("(none)"), QString());
				for (const std::string& c : choices)
					box->addItem(QString::fromStdString(c), QString::fromStdString(c));
				box->setEnabled(!choices.empty());
			}
			if (current.size() > 0)
				row.first->setCurrentIndex(std::max(0, row.first->findData(QString::fromStdString(current[0]))));
			if (current.size() > 1)
				row.second->setCurrentIndex(std::max(0, row.second->findData(QString::fromStdString(current[1]))));

			m_grid->addWidget(new QLabel(QString::fromUtf8(PA::Actions()[a].localized), owner), r, 0);
			m_grid->addWidget(new QLabel(h == 0 ? tr("Left") : tr("Right"), owner), r, 1);
			m_grid->addWidget(row.first, r, 2);
			m_grid->addWidget(row.second, r, 3);
			m_rows.push_back(row);
			const size_t index = m_rows.size() - 1;
			for (QComboBox* box : {row.first, row.second})
			{
				connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
					[this, index](int) { onRowChanged(m_rows[index]); });
			}
			r++;
		}
	}
	m_updating = false;
}

void PadXRBindingsWidget::onRowChanged(const Row& row)
{
	if (m_updating)
		return;
	std::vector<std::string> paths;
	for (QComboBox* box : {row.first, row.second})
	{
		const std::string p = box->currentData().toString().toStdString();
		if (!p.empty() && std::find(paths.begin(), paths.end(), p) == paths.end())
			paths.push_back(p);
	}
	std::string why;
	if (!m_model.SetPaths(currentProfile(), row.action, row.hand, paths, &why))
	{
		m_status->setText(QString::fromStdString(why));
		rebuildRows();
		return;
	}
	m_status->clear();
	saveToSettings();
}

void PadXRBindingsWidget::resetToDefaults()
{
	m_model.ResetToDefaults();
	saveToSettings();
	rebuildRows();
	m_status->setText(tr("Every PadXR binding is back to its default."));
}

void PadXRBindingsWidget::buildRemap(QWidget* contents, QVBoxLayout* layout)
{
	QLabel* hint = new QLabel(m_per_game ?
								  tr("What each VR controller input presses in this game. Every player uses this map. An input "
									 "set to the same as the global map follows the global map. Takes effect at once.") :
								  tr("Change what each VR controller input presses. Every player uses this map; a game can "
									 "have its own in its properties. Takes effect at once, also while a game is running."),
		contents);
	hint->setWordWrap(true);
	layout->addWidget(hint);
	QGridLayout* grid = new QGridLayout();
	for (int i = 0; i < MO::kMapInputCount; i++)
	{
		const MO::MapInput in = static_cast<MO::MapInput>(i);
		grid->addWidget(new QLabel(QString::fromStdString(PM::InputName(in) + ":"), contents), i, 0);
		QComboBox* box = new QComboBox(contents);
		box->setObjectName(QStringLiteral("padMotionRemap_%1").arg(QString::fromUtf8(PM::InputValue(in))));
		for (const s8 t : PM::Choices(in))
			box->addItem(QString::fromStdString(PM::TargetName(t)), static_cast<int>(t));
		grid->addWidget(box, i, 1);
		m_remap[static_cast<size_t>(i)] = box;
		connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, i](int) { onRemapChanged(i); });
	}
	grid->setColumnStretch(2, 1);
	layout->addLayout(grid);
	QHBoxLayout* row = new QHBoxLayout();
	QPushButton* reset = new QPushButton(m_per_game ? tr("Use the Global Map") : tr("Reset Map to Defaults"), contents);
	row->addWidget(reset);
	row->addStretch(1);
	layout->addLayout(row);
	m_remap_status = new QLabel(contents);
	m_remap_status->setWordWrap(true);
	layout->addWidget(m_remap_status);
	connect(reset, &QPushButton::clicked, this, &PadXRBindingsWidget::resetRemap);
}

void PadXRBindingsWidget::loadRemap()
{
	PM::KeyValues global, game;
	{
		const auto lock = Host::GetSettingsLock();
		if (const SettingsInterface* base = Host::Internal::GetBaseSettingsLayer())
			global = base->GetKeyValueList(PB::kSettingsSection);
	}
	if (m_per_game)
		game = dialog()->getSettingsInterface()->GetKeyValueList(PB::kSettingsSection);
	const PM::Resolved r = PM::Resolve(global, m_per_game ? &game : nullptr);
	m_remap_below = m_per_game ? r.global : MO::DefaultPadMap();
	m_remap_map = r.map;
	const size_t refused = (m_per_game ? r.game_report : r.global_report).refused.size();
	m_remap_status->setText(refused ? tr("%n saved map entr(ies) were not valid and are not used.", "", static_cast<int>(refused)) :
									  QString());
	const bool was = m_updating;
	m_updating = true;
	for (int i = 0; i < MO::kMapInputCount; i++)
		m_remap[static_cast<size_t>(i)]->setCurrentIndex(
			std::max(0, m_remap[static_cast<size_t>(i)]->findData(static_cast<int>(m_remap_map[static_cast<size_t>(i)]))));
	m_updating = was;
}

void PadXRBindingsWidget::onRemapChanged(int input)
{
	if (m_updating)
		return;
	const s8 target = static_cast<s8>(m_remap[static_cast<size_t>(input)]->currentData().toInt());
	std::string why;
	if (!PM::Assign(m_remap_map, static_cast<MO::MapInput>(input), target, &why))
	{
		m_remap_status->setText(QString::fromStdString(why));
		loadRemap();
		return;
	}
	saveRemap();
	loadRemap();
	if (m_remap_status->text().isEmpty())
		m_remap_status->setText(tr("%1 now presses %2.")
									.arg(QString::fromStdString(PM::InputName(static_cast<MO::MapInput>(input))),
										QString::fromStdString(PM::TargetName(m_remap_map[static_cast<size_t>(input)]))));
	refreshPadMotion();
}

void PadXRBindingsWidget::saveRemap()
{
	if (m_per_game)
	{
		SettingsInterface* sif = dialog()->getSettingsInterface();
		PM::Save(m_remap_map, m_remap_below, [sif](const std::string& key, const std::optional<std::string>& value) {
			if (value)
				sif->SetStringValue(PB::kSettingsSection, key.c_str(), value->c_str());
			else
				sif->DeleteValue(PB::kSettingsSection, key.c_str());
		});
		dialog()->saveAndReloadGameSettings();
		return;
	}
	PM::Save(m_remap_map, m_remap_below, [](const std::string& key, const std::optional<std::string>& value) {
		if (value)
			Host::SetBaseStringSettingValue(PB::kSettingsSection, key.c_str(), value->c_str());
		else
			Host::RemoveBaseSettingValue(PB::kSettingsSection, key.c_str());
	});
	Host::CommitBaseSettingChanges();
	g_emu_thread->applySettings();
}

void PadXRBindingsWidget::resetRemap()
{
	m_remap_map = m_remap_below;
	saveRemap();
	loadRemap();
	m_remap_status->setText(m_per_game ? tr("This game uses the global map.") : tr("The map is back to its default."));
	refreshPadMotion();
}

#include "moc_PadXRBindingsWidget.cpp"
