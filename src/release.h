#pragma once
#include <QtCore/qstring.h>
namespace novelty {
QString releaseVersion();
QString managedInstallRoot();
void holdReleaseLock();
}
