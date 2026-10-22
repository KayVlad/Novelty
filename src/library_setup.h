#pragma once
#include "core.h"
#include <memory>

namespace novelty {
// Inspection never initializes or repairs an existing .novelty directory.
QString setupLibraryPath(const QString &input);
bool existingSetupLibrary(const QString &root);
std::unique_ptr<Library> prepareSetupLibrary(const QString &path, const QString &defaultRecipe);
}
