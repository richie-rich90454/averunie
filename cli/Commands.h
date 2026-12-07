#pragma once

#include <QString>
#include <QStringList>

namespace averunie::cli {

[[nodiscard]] QString helpText();

/// Runs one command line (without the program name) and returns the exit code.
int dispatch(const QStringList &arguments);

} // namespace averunie::cli
