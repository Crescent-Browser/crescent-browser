// Copyright 2026 Crescent Authors. MIT License.
// Public keys a filter-list key file may not pin, in canonical base64. Written by
// `python3 -B tests/filter_list_manifest_test.py --write-refused-keys` (and --write-vectors): do not edit it by
// hand. A test holds it to the vectors and to release/update-signing-keys.json.
#pragma once

#include <string_view>

namespace crescent::filter_list {

// Published in the conformance vectors of this format or of the update manifest: refused except in tests.
inline constexpr std::string_view kTestPublicKeys[] = {
    "PUAXw+hDiVqStwqnTRt+vJyYLM8uxJaMwM1V8Sr0Zgw=",
    "SSxupvReG8QsywerXdWgirQcg8iPpe9yrxvqMl9Gu9I=",
    "WK+YmiSoE3wkOYb3HkwOypTuqRxm3vHFsBjz3qw0TgU=",
    "nbMYesM5P/gHW/MTXTmbkspO56giRkTL1kBXnaySCuw=",
    "sAHR1Kd50+fWFx0z0089YknJT5w2RXqej/sss3xtjzw=",
    "t2R3ESM70rckWwiDMtcmdti0QdG9A020+iHe/QaSHgs=",
    "uzpn4xrasjdlp3ptkBgPHt/mAhNIDkZ+njr52y3h0pM=",
};
// The app-update keys: they never sign lists.
inline constexpr std::string_view kAppUpdatePublicKeys[] = {
    "kcKj7EzPilA8h6E3zPd1yp3mqJFjVUHgpUrpuxq9Gs8=",
};

}  // namespace crescent::filter_list
