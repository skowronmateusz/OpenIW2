// The HTTP GET of the update check (src/ui/updatecheck.h) with NSURLSession; blocking, call it off the main thread.
#pragma once
#include "ui/updatecheck.h"

namespace iw2 {
ui::HttpResponse httpGetNative(const std::string& url, const std::string& userAgent, double timeoutSec);
}
