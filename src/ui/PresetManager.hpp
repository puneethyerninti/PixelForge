#pragma once

#include "core/Types.hpp"

#include <QSettings>
#include <QString>
#include <vector>

namespace pixelforge::ui {

struct ProcessingPreset {
    QString name;
    bool builtIn = false;
    core::ProcessingOptions options;
};

class PresetManager {
public:
    [[nodiscard]] static std::vector<ProcessingPreset> loadAllPresets();
    static void saveCustomPreset(const QString& name, const core::ProcessingOptions& options);
    static void deleteCustomPreset(const QString& name);

    static void saveLastOptions(const core::ProcessingOptions& options);
    [[nodiscard]] static core::ProcessingOptions loadLastOptions();

private:
    static void writeOptionsToSettings(QSettings& settings, const core::ProcessingOptions& opts);
    [[nodiscard]] static core::ProcessingOptions readOptionsFromSettings(const QSettings& settings);
};

} // namespace pixelforge::ui
