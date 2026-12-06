#pragma once

#include <QString>

namespace averunie {

struct ApplicationOptions
{
    bool portable = false;
    QString dataDirectory;
    QString documentToOpen;
};

} // namespace averunie
