// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCH_SAMPLES_HPP
#define WEBCPP_DATA_FORMATS_BENCH_SAMPLES_HPP

#include "bencode/cases.hpp"

#include <webcpp/codecs.hpp>

#include <boost/describe/members.hpp>
#include <boost/mp11/list.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string_view>
#include <type_traits>

namespace sample {

// Each single-threaded driver sets this mode once before registering any samples.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
inline bool check_only{};

inline void require(bool ok, std::string_view operation) {
    if (!ok) {
        std::cerr << "Benchmark check failed in " << operation << '\n';
        std::exit(2);
    }
}

// Make the result and its reachable memory visible to the compiler.
template <class T>
void observe(T const& value) {
#if defined(__GNUC__) || defined(__clang__)
    asm volatile("" : : "g"(&value) : "memory");
#else
    static void const* volatile barrier;
    barrier = &value;
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

// Capture an owning result after construction and before its destruction.
// Only allocations made inside the current operation contribute.
template <class T>
void retain(T const& value) {
    observe(value);
#ifdef COUNT_HEAP
    retain_count();
#endif
}

template <class Parser, class Cursor, class Record, class Serializer>
bool begin(int argc, char** argv) {
    require(argc == 2, "expected --check, --sizes or --run");
    std::string_view const mode(argv[1]);
    if (mode == "--sizes") {
        std::cout << "type,bytes\nparser," << sizeof(Parser) << "\ncursor," << sizeof(Cursor)
                  << "\nindex_record," << sizeof(Record) << "\nserializer," << sizeof(Serializer)
                  << '\n';
        return false;
    }
    check_only = mode == "--check";
    require(check_only || mode == "--run", "arguments");
    if (check_only) {
        std::cout << "case,operation,bytes,iterations\n";
    } else {
#ifndef NDEBUG
        require(false, "measurement requires a release build");
#endif
#ifdef COUNT_HEAP
        std::cout << "case,operation,bytes,new_calls,peak_requested_bytes,retained_bytes\n";
#else
        std::cout << "case,operation,bytes,sample,iterations,batch_ns\n";
#endif
    }
    return true;
}

// Change a scalar in a populated fixture without changing its shape or capacity.
// A decoder that reports success without updating the destination must fail the check.
template <class T>
void change_first_value(T& value) {
    if constexpr (std::is_arithmetic_v<T>) {
        value = value == T{} ? T{1} : T{};
    } else if constexpr (requires { value.front(); }) {
        require(!value.empty(), "nonempty reuse fixture");
        change_first_value(value.front());
    } else {
        using fields = boost::describe::describe_members<T, boost::describe::mod_public>;
        change_first_value(value.*boost::mp11::mp_front<fields>::pointer);
    }
}

struct workload {
    std::string_view name;
    std::size_t bytes;
    std::size_t iterations;

    template <class F>
    void measure(std::string_view operation, F&& run) const {
        auto const invoke = [&](bool verify) {
            if constexpr (std::is_invocable_v<F&, bool>) {
                run(verify);
            } else {
                run();
            }
        };
        invoke(true);
        if (check_only) {
            std::cout << name << ',' << operation << ',' << bytes << ',' << iterations << '\n';
            return;
        }
#ifdef COUNT_HEAP
        start_count();
        invoke(false);
        auto const stats = stop_count();
        std::cout << name << ',' << operation << ',' << bytes << ',' << stats.calls << ','
                  << stats.peak << ',';
        if (stats.captured) {
            std::cout << stats.retained;
        }
        std::cout << '\n';
#else
        using clock = std::chrono::steady_clock;
        for (int i = 0; i < 4; ++i) {
            invoke(false);
        }
        for (int i = 1; i <= 31; ++i) {
            auto const start = clock::now();
            for (std::size_t j = 0; j < iterations; ++j) {
                invoke(false);
            }
            auto const ns =
                std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - start);
            require(ns.count() > 0, operation);
            std::cout << name << ',' << operation << ',' << bytes << ',' << i << ',' << iterations
                      << ',' << ns.count() << '\n';
        }
#endif
    }

    template <class Serializer, class Format, class Input, class T>
    void conversions(Format format, Input const& input, T const& value) const {
        namespace codecs = webcpp::codecs;
        auto const original = std::as_bytes(std::span(input));
        measure("codecs_decode", [&](bool verify) {
            auto const out = codecs::decode<T>(format, input);
            require(out && (!verify || *out == value), "decode");
            retain(*out);
        });
        auto decode = [&](T& out, bool verify) {
            auto const result = codecs::decode_into(format, input, out);
            require(result && (!verify || out == value), "decode_into");
            retain(out);
        };
        measure("decode_into", [&](bool verify) {
            T out{};
            decode(out, verify);
        });
        T reused{};
        decode(reused, true);
        change_first_value(reused);
        require(reused != value, "distinct reuse fixture");
        measure("decode_into_reuse", [&](bool verify) { decode(reused, verify); });
        measure("codecs_encode", [&](bool verify) {
            auto const out = codecs::encode(format, value);
            require(
                out && (!verify || std::ranges::equal(std::as_bytes(std::span(*out)), original)),
                "encode");
            retain(*out);
        });
        measure("round_trip", [&](bool verify) {
            T out{};
            {
                auto const encoded = codecs::encode(format, value);
                require(encoded.has_value(), "round trip encode");
                auto const result = codecs::decode_into(format, *encoded, out);
                require(result && (!verify || out == value), "round trip decode");
            }
            retain(out);
        });
        auto const drain = [&](std::string_view name, std::size_t size) {
            measure(name, [&](bool verify) {
                Serializer serializer;
                serializer.reset(&value);
                boost::system::error_code ec;
                // Only the written prefix is read. Clearing the whole buffer would time extra work.
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
                std::array<char, 4096> buffer;
                std::size_t at = 0;
                while (!serializer.done()) {
                    auto const part = serializer.read(buffer.data(), size, ec);
                    require(!ec && (!part.empty() || serializer.done()) &&
                                part.size() <= original.size() - at,
                            name);
                    if (verify) {
                        require(part.size() <= size, name);
                        auto const expected = original.subspan(at, part.size());
                        require(
                            std::ranges::equal(std::as_bytes(std::span(part)), expected) &&
                                std::ranges::equal(
                                    std::as_bytes(std::span(buffer).first(part.size())), expected),
                            name);
                    }
                    observe(buffer);
                    at += part.size();
                }
                require(at == original.size(), name);
            });
        };
        drain("serializer_1", 1);
        drain("serializer_64", 64);
        drain("serializer_4096", 4096);
    }
};

}  // namespace sample

#endif
