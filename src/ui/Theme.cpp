#include "ui/Theme.hpp"

#include <QApplication>
#include <QFont>
#include <QStyleFactory>

namespace pixelforge::ui {

void applyModernDarkTheme(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));

    QFont defaultFont = app.font();
    defaultFont.setPointSize(10);
    app.setFont(defaultFont);

    const char* qss = R"QSS(
        QMainWindow, QDialog {
            background-color: #16181D;
            color: #E6E9EF;
        }
        QWidget {
            color: #E6E9EF;
        }
        QToolBar {
            background-color: #1D2027;
            border: none;
            border-bottom: 1px solid #2D323D;
            spacing: 6px;
            padding: 6px 10px;
        }
        QToolBar QToolButton {
            background-color: #252932;
            border: 1px solid #323846;
            border-radius: 6px;
            padding: 6px 12px;
            color: #E6E9EF;
            font-weight: 500;
        }
        QToolBar QToolButton:hover {
            background-color: #2E3440;
            border-color: #4F8EF7;
        }
        QToolBar QToolButton:checked {
            background-color: #254170;
            border-color: #4F8EF7;
            color: #FFFFFF;
        }
        QGroupBox {
            background-color: #1E2128;
            border: 1px solid #2D323D;
            border-radius: 8px;
            margin-top: 14px;
            padding: 12px 10px 10px 10px;
            font-weight: 600;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 12px;
            padding: 0 6px;
            color: #A6B0C3;
            background-color: #1E2128;
        }
        QLabel {
            background-color: transparent;
        }
        QLabel#SectionTitle {
            font-size: 13px;
            font-weight: 700;
            color: #F3F5F9;
        }
        QLabel#MutedLabel {
            color: #8E97A8;
            font-size: 11px;
        }
        QFrame#CardFrame {
            background-color: #1E2128;
            border: 1px solid #2D323D;
            border-radius: 8px;
        }
        QListWidget {
            background-color: #1A1D23;
            border: 1px solid #2D323D;
            border-radius: 6px;
            padding: 4px;
            outline: none;
        }
        QListWidget::item {
            padding: 7px 8px;
            border-radius: 5px;
            margin-bottom: 2px;
        }
        QListWidget::item:hover {
            background-color: #252A34;
        }
        QListWidget::item:selected {
            background-color: #29467A;
            color: #FFFFFF;
        }
        QPushButton {
            background-color: #272C36;
            border: 1px solid #363D4B;
            border-radius: 6px;
            padding: 6px 12px;
            color: #E6E9EF;
            font-weight: 500;
        }
        QPushButton:hover {
            background-color: #303744;
            border-color: #4F8EF7;
        }
        QPushButton:pressed {
            background-color: #212630;
        }
        QPushButton:disabled {
            background-color: #1F232A;
            border-color: #282D37;
            color: #636B7A;
        }
        QPushButton#PrimaryButton {
            background-color: #3B7DDD;
            border: 1px solid #4F8EF7;
            color: #FFFFFF;
            font-weight: 600;
            padding: 8px 14px;
        }
        QPushButton#PrimaryButton:hover {
            background-color: #4B8BE8;
        }
        QPushButton#PrimaryButton:disabled {
            background-color: #233654;
            border-color: #2B4268;
            color: #7D95BC;
        }
        QPushButton#DangerButton {
            background-color: #5C252B;
            border: 1px solid #8A333C;
            color: #FFD6DA;
        }
        QPushButton#DangerButton:hover {
            background-color: #732C34;
        }
        QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox {
            background-color: #15181E;
            border: 1px solid #323846;
            border-radius: 5px;
            padding: 4px 8px;
            min-height: 22px;
            color: #E6E9EF;
        }
        QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus {
            border-color: #4F8EF7;
        }
        QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QComboBox:disabled {
            background-color: #1A1D23;
            color: #636B7A;
        }
        QComboBox::drop-down {
            border: none;
            width: 22px;
        }
        QComboBox QAbstractItemView {
            background-color: #1E2128;
            border: 1px solid #363D4B;
            selection-background-color: #29467A;
        }
        QSlider::groove:horizontal {
            border: none;
            height: 6px;
            background: #2C313C;
            border-radius: 3px;
        }
        QSlider::sub-page:horizontal {
            background: #4F8EF7;
            border-radius: 3px;
        }
        QSlider::handle:horizontal {
            background: #F3F5F9;
            border: 2px solid #4F8EF7;
            width: 14px;
            height: 14px;
            margin: -5px 0;
            border-radius: 8px;
        }
        QCheckBox {
            spacing: 7px;
        }
        QCheckBox::indicator {
            width: 16px;
            height: 16px;
            border-radius: 4px;
            border: 1px solid #424A5C;
            background-color: #15181E;
        }
        QCheckBox::indicator:checked {
            background-color: #4F8EF7;
            border-color: #4F8EF7;
        }
        QProgressBar {
            background-color: #15181E;
            border: 1px solid #2D323D;
            border-radius: 5px;
            text-align: center;
            height: 18px;
        }
        QProgressBar::chunk {
            background-color: #38D399;
            border-radius: 4px;
        }
        QScrollArea {
            border: none;
            background-color: transparent;
        }
        QScrollBar:vertical {
            background: #16181D;
            width: 10px;
            margin: 0;
        }
        QScrollBar::handle:vertical {
            background: #313744;
            border-radius: 5px;
            min-height: 24px;
        }
        QScrollBar::handle:vertical:hover {
            background: #444C5E;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0;
        }
        QStatusBar {
            background-color: #1A1D23;
            border-top: 1px solid #2D323D;
            color: #9CA6B8;
        }
        QSplitter::handle {
            background-color: #252932;
        }
        QTabWidget::pane {
            border: 1px solid #2D323D;
            border-radius: 8px;
            background-color: #1A1D23;
            top: -1px;
        }
        QTabBar::tab {
            background-color: #1E2128;
            border: 1px solid #2D323D;
            border-bottom: none;
            border-top-left-radius: 6px;
            border-top-right-radius: 6px;
            padding: 7px 14px;
            margin-right: 3px;
            color: #9CA6B8;
            font-weight: 600;
        }
        QTabBar::tab:hover {
            background-color: #252932;
            color: #E6E9EF;
        }
        QTabBar::tab:selected {
            background-color: #254170;
            border-color: #4F8EF7;
            color: #FFFFFF;
        }
    )QSS";

    app.setStyleSheet(QString::fromUtf8(qss));
}

void applyCleanLightTheme(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));

    QFont defaultFont = app.font();
    defaultFont.setPointSize(10);
    app.setFont(defaultFont);

    const char* qss = R"QSS(
        QMainWindow, QDialog { background-color: #F4F6FA; color: #1E2430; }
        QWidget { color: #1E2430; }
        QToolBar {
            background-color: #FFFFFF;
            border: none;
            border-bottom: 1px solid #DCE2EC;
            spacing: 6px;
            padding: 6px 10px;
        }
        QToolBar QToolButton {
            background-color: #F0F3F8;
            border: 1px solid #D4DCE8;
            border-radius: 6px;
            padding: 6px 12px;
            color: #1E2430;
            font-weight: 500;
        }
        QToolBar QToolButton:hover { background-color: #E3EAF4; border-color: #3B7DDD; }
        QToolBar QToolButton:checked { background-color: #3B7DDD; border-color: #2B6BC9; color: #FFFFFF; }
        QGroupBox {
            background-color: #FFFFFF;
            border: 1px solid #DCE2EC;
            border-radius: 8px;
            margin-top: 14px;
            padding: 12px 10px 10px 10px;
            font-weight: 600;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 12px;
            padding: 0 6px;
            color: #4D5870;
            background-color: #FFFFFF;
        }
        QLabel { background-color: transparent; }
        QLabel#SectionTitle { font-size: 13px; font-weight: 700; color: #151A24; }
        QLabel#MutedLabel { color: #637085; font-size: 11px; }
        QFrame#CardFrame { background-color: #FFFFFF; border: 1px solid #DCE2EC; border-radius: 8px; }
        QListWidget {
            background-color: #FFFFFF;
            border: 1px solid #DCE2EC;
            border-radius: 6px;
            padding: 4px;
            outline: none;
        }
        QListWidget::item { padding: 7px 8px; border-radius: 5px; margin-bottom: 2px; }
        QListWidget::item:hover { background-color: #EFF3FA; }
        QListWidget::item:selected { background-color: #3B7DDD; color: #FFFFFF; }
        QPushButton {
            background-color: #FFFFFF;
            border: 1px solid #CCD5E3;
            border-radius: 6px;
            padding: 6px 12px;
            color: #1E2430;
            font-weight: 500;
        }
        QPushButton:hover { background-color: #F2F6FC; border-color: #3B7DDD; }
        QPushButton:disabled { background-color: #EEF1F6; border-color: #DCE2EC; color: #9AA5B8; }
        QPushButton#PrimaryButton {
            background-color: #3B7DDD;
            border: 1px solid #2D6DCD;
            color: #FFFFFF;
            font-weight: 600;
            padding: 8px 14px;
        }
        QPushButton#PrimaryButton:hover { background-color: #2E6ECB; }
        QPushButton#DangerButton {
            background-color: #FEE2E2;
            border: 1px solid #EF4444;
            color: #991B1B;
        }
        QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox {
            background-color: #FFFFFF;
            border: 1px solid #CBD4E1;
            border-radius: 5px;
            padding: 4px 8px;
            min-height: 22px;
            color: #1E2430;
        }
        QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: #3B7DDD; }
        QComboBox QAbstractItemView {
            background-color: #FFFFFF;
            border: 1px solid #CBD4E1;
            selection-background-color: #3B7DDD;
            selection-color: #FFFFFF;
        }
        QSlider::groove:horizontal { border: none; height: 6px; background: #D8E0EC; border-radius: 3px; }
        QSlider::sub-page:horizontal { background: #3B7DDD; border-radius: 3px; }
        QSlider::handle:horizontal {
            background: #FFFFFF;
            border: 2px solid #3B7DDD;
            width: 14px; height: 14px; margin: -5px 0; border-radius: 8px;
        }
        QCheckBox::indicator {
            width: 16px; height: 16px; border-radius: 4px;
            border: 1px solid #9AA7BC; background-color: #FFFFFF;
        }
        QCheckBox::indicator:checked { background-color: #3B7DDD; border-color: #3B7DDD; }
        QProgressBar {
            background-color: #EAEFF7;
            border: 1px solid #CBD4E1;
            border-radius: 5px;
            text-align: center;
            height: 18px;
        }
        QProgressBar::chunk { background-color: #10B981; border-radius: 4px; }
        QTabWidget::pane { border: 1px solid #DCE2EC; border-radius: 8px; background-color: #F9FAFC; top: -1px; }
        QTabBar::tab {
            background-color: #EAEEF5;
            border: 1px solid #DCE2EC;
            border-bottom: none;
            border-top-left-radius: 6px;
            border-top-right-radius: 6px;
            padding: 7px 14px;
            margin-right: 3px;
            color: #4D5870;
            font-weight: 600;
        }
        QTabBar::tab:selected { background-color: #3B7DDD; border-color: #3B7DDD; color: #FFFFFF; }
        QStatusBar { background-color: #FFFFFF; border-top: 1px solid #DCE2EC; color: #546075; }
    )QSS";

    app.setStyleSheet(QString::fromUtf8(qss));
}

} // namespace pixelforge::ui
