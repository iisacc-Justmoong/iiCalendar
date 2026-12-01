#pragma once
#include <algorithm>
#include <string_view>

namespace iiCalendarIntegration::detail {
// Only bounded, absolute web URLs from an explicitly designated conference
// field are exposed. The caller decides how and whether to open the URL.
[[nodiscard]] inline bool conferenceWebLink(std::string_view value) noexcept {
    if(value.empty() || value.size()>2048)return false;
    if(value.starts_with("https://"))value.remove_prefix(8);
    else if(value.starts_with("http://"))value.remove_prefix(7);
    else return false;
    const auto authority=value.substr(0,value.find_first_of("/?#"));
    return !authority.empty() && authority.find('@')==authority.npos &&
        std::ranges::none_of(value,[](unsigned char c){return c<=0x20 || c==0x7f || c=='\\';});
}
}
