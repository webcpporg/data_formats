// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// reason: the encoder backpatches lengths, so a forward-only sink is refused
// when the encoder type is formed.
#include <webcpp/data_formats/bson/encoder.hpp>

#include <webcpp/wire/sink.hpp>

int main() {
    webcpp::wire::packet p;
    webcpp::wire::packet_sink sink{&p};
    webcpp::data_formats::bson::encoder<webcpp::wire::packet_sink> encoder(sink);
    return encoder.done() ? 0 : 1;
}
