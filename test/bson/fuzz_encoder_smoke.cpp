// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Deterministic smoke run of the encoder fuzz entry (splitmix64, seed
// 0x0e4c0de2026): random byte strings of every length up to 96, then
// operation sequences that follow the encoder's protocol nine times in ten
// and pick any operation otherwise, so completed documents and refusals at
// every state are both exercised.

#include <cstddef>
#include <cstdint>
#include <print>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name for the target
extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const*, std::size_t);

namespace {

/** The splitmix64 sequence every smoke input is drawn from. */
struct splitmix {
    std::uint64_t state = 0x0e4c0de2026ULL;

    std::uint64_t operator()() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }
};

/** Where a protocol-following sequence stands: the opcodes of fuzz_encoder.cpp. */
enum ctx : std::uint8_t { document, value, array, scope, scope_done };

/** Append a text operand: a length below four, then its bytes. */
void text(std::vector<std::uint8_t>& ops, splitmix& next) {
    auto const n = next() % 4;
    ops.push_back(static_cast<std::uint8_t>(n));
    for (std::uint64_t i = 0; i < n; ++i) {
        ops.push_back(static_cast<std::uint8_t>(next() % 3 == 0 ? next() : 'a' + (next() % 26)));
    }
}

/** Append the operation of a value: a container, a text value or a scalar. */
void value_operation(std::vector<std::uint8_t>& ops, std::vector<ctx>& stack, splitmix& next) {
    switch (next() % 6) {
        case 0:
            ops.push_back(0);
            stack.push_back(document);
            break;
        case 1:
            ops.push_back(2);
            stack.push_back(array);
            break;
        case 2:
            ops.push_back(18);
            text(ops, next);
            stack.push_back(scope);
            break;
        case 3:
            ops.push_back(9);
            text(ops, next);
            break;
        case 4:
            ops.push_back(14);
            text(ops, next);
            text(ops, next);
            break;
        default:
            ops.push_back(static_cast<std::uint8_t>(6 + (next() % 2)));
            ops.push_back(static_cast<std::uint8_t>(next()));
            break;
    }
}

/** Append the next operation: the protocol's nine times in ten, any otherwise. */
void step(std::vector<std::uint8_t>& ops, std::vector<ctx>& stack, splitmix& next) {
    if (next() % 10 == 0) {
        ops.push_back(static_cast<std::uint8_t>(next() % 24));
        return;
    }
    auto const top = stack.back();
    auto const r = next() % 8;
    if (top == document) {
        if (r == 0 || stack.size() > 6) {
            ops.push_back(1);
            stack.pop_back();
        } else {
            ops.push_back(4);
            text(ops, next);
            stack.push_back(value);
        }
        return;
    }
    if (top == scope) {
        ops.push_back(0);
        stack.back() = scope_done;
        stack.push_back(document);
        return;
    }
    if (top == scope_done) {
        ops.push_back(19);
        stack.pop_back();
        return;
    }
    if (top == array && r == 0) {
        ops.push_back(3);
        stack.pop_back();
        return;
    }
    if (top == value) {
        stack.pop_back();
    }
    value_operation(ops, stack, next);
}

/** An operation sequence that follows the encoder's protocol, after its two header bytes. */
std::vector<std::uint8_t> protocol_sequence(splitmix& next) {
    std::vector<std::uint8_t> ops{static_cast<std::uint8_t>(next() & 0xfeU), 7, 0};
    std::vector<ctx> stack{document};
    while (!stack.empty() && ops.size() < 200) {
        step(ops, stack, next);
    }
    return ops;
}

}  // namespace

int main() {
    splitmix next;
    std::size_t runs = 0;
    for (int trial = 0; trial < 400; ++trial) {
        for (std::size_t n = 0; n <= 96; ++n) {
            std::vector<std::uint8_t> input(n);
            for (auto& b : input) {
                b = static_cast<std::uint8_t>(next());
            }
            LLVMFuzzerTestOneInput(input.data(), input.size());
            ++runs;
        }
    }
    for (int trial = 0; trial < 4000; ++trial) {
        auto const ops = protocol_sequence(next);
        LLVMFuzzerTestOneInput(ops.data(), ops.size());
        ++runs;
    }
    // Capacity 0x40 (growable), depth 3: { "k": [1, "s"], "w": code with scope {} }.
    std::vector<std::uint8_t> const complete{
        0x40, 2,       // capacity, depth
        0,             // begin_document
        4,    1, 'k',  // key "k"
        2,             // begin_array
        6,    1,       // int32 1
        9,    1, 's',  // string "s"
        3,             // end_array
        5,    1, 'w',  // key "w"
        18,   0,       // begin_code_with_scope ""
        0,    1,       // scope document
        19,            // end_code_with_scope
        1,             // end_document
    };
    LLVMFuzzerTestOneInput(complete.data(), complete.size());
    // The same into a 9-byte span: a sink failure, kept afterwards.
    auto small = complete;
    small[0] = 9;
    LLVMFuzzerTestOneInput(small.data(), small.size());
    std::println("encoder fuzz smoke: {} inputs", runs + 2);
    return 0;
}
