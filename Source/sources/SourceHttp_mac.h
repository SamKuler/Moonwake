#pragma once

#include "SourceHttp.h"
#import <Foundation/Foundation.h>

namespace sourceHttp
{
[[nodiscard]] SourceHttpResponse requestWithConfiguration (const SourceHttpRequest&, NSURLSessionConfiguration*,
                                                           const std::function<bool()>& isCancelled, SourceHttpSink);
}
