// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

#ifndef WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_PARSER_FOR_HPP
#define WEBCPP_DATA_FORMATS_BENCODE_ADAPTERS_PARSER_FOR_HPP

#include <webcpp/data_formats/bencode/config.hpp>

#include <webcpp/data_formats/bencode/adapters/record.hpp>
#include <webcpp/data_formats/bencode/basic_parser.hpp>

#include <boost/config.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace webcpp::data_formats::bencode::adapters::detail {

/** Borrow one callback argument while dispatching it down the active schema. */
struct input_step {
    /** Kind of argument delivered to the current destination. */
    enum operation {
        /** Start a sequence. */
        array_begin,
        /** Finish a sequence. */
        array_end,
        /** Start a record or map. */
        object_begin,
        /** Finish a record or map. */
        object_end,
        /** Announce a complete key length. */
        key_size,
        /** Continue a fragmented key. */
        key_part,
        /** Deliver the final key bytes. */
        key,
        /** Prepare a byte string. */
        bytes_begin,
        /** Continue a fragmented byte string. */
        bytes_part,
        /** Deliver the final payload bytes. */
        bytes,
        /** Supply a signed integer. */
        signed_number,
        /** Supply an integer above the signed maximum. */
        unsigned_number,
        /** Report a valid integer outside machine range. */
        overflow,
    };

    /** Current callback operation. */
    operation op;

    /** Current fragment, valid only during this dispatch. */
    std::string_view text{};
    /** Key length, cumulative key bytes or integer bits, according to op. */
    std::uint64_t count{};
};

/** Record a failed conversion and stop advancing the destination. */
inline bool reject(code& ec, errc why = errc::conversion_failed) {
    ec = why;
    return false;
}

// Each state returns true for a complete value, false for a pending value
// or an error. The grammar and the budgets belong to basic_parser.
/** Assign one scalar, retaining only string fragments in the typed destination. */
template <class T, bool Reuse = false>
struct read_state {
    /** Range-check an integer or accumulate bytes until the last fragment. */
    BOOST_FORCEINLINE bool accept(T& out, input_step const& step, code& ec) {
        using enum input_step::operation;
        if constexpr (number<T>) {
            auto const assign = [&](auto value) {
                if (!std::in_range<T>(value)) {
                    return reject(ec, errc::integer_overflow);
                }
                out = static_cast<T>(value);
                return true;
            };
            if (step.op == signed_number) {
                return assign(static_cast<std::int64_t>(step.count));
            }
            if (step.op == unsigned_number) {
                return assign(step.count);
            }
            if (step.op == overflow) {
                return reject(ec, errc::integer_overflow);
            }
        } else {
            if (step.op == bytes_begin) {
                out.clear();
                return false;
            }
            if (step.op == bytes_part || step.op == bytes) {
                if (!step.text.empty()) {
                    out.append(step.text);
                }
                return step.op == bytes;
            }
        }
        return reject(ec, errc::type_mismatch);
    }
};

/** Check the announced size before matching any fragments of the next record key. */
template <class Layout>
bool match_key(std::size_t index, input_step const& step, code& ec) {
    if (index == Layout::count) {
        return reject(ec);
    }
    auto const name = Layout::names[index];
    if (step.op == input_step::key_size) {
        return step.count == name.size() || reject(ec);
    }
    if (step.count > name.size() || step.text.size() > step.count ||
        name.substr(step.count - step.text.size(), step.text.size()) != step.text) {
        return reject(ec);
    }
    return true;
}

/** Match each field name incrementally, without allocating storage for it. */
template <record T, bool Reuse>
struct read_state<T, Reuse> {
    /** Effective dictionary names and their member pointers. */
    using layout = schema<T>;
    /** Typed state of the active field. */
    template <class M>
    using member_state = read_state<M, Reuse>;
    /** State for the current field. */
    field_state<T, member_state> child;
    /** Expected member in canonical order. */
    std::size_t index{};
    /** Expected position in a described record. */
    enum class phase {
        /** Expect the dictionary opener. */
        open,
        /** Check the next key or closing marker. */
        name,
        /** Route events to the active member. */
        value,
    };
    /** Current record position. */
    phase state{};

    /** Check the next key fragment or advance its mapped member. */
    bool accept(T& out, input_step const& step, code& ec) {
        using enum input_step::operation;
        if (state == phase::open) {
            if (step.op != object_begin) {
                return reject(ec, errc::type_mismatch);
            }
            state = phase::name;
        } else if (state == phase::value) {
            layout::visit(out, index, [&](auto& member) {
                using member_type = std::remove_reference_t<decltype(member)>;
                if (child.template get<member_type>().accept(member, step, ec)) {
                    child.finish();
                    ++index;
                    state = phase::name;
                }
            });
        } else if (step.op == object_end) {
            return index == layout::count || reject(ec);
        } else if (match_key<layout>(index, step, ec) && step.op == key) {
            state = phase::value;
        }
        return false;
    }
};

/** An unfinished element stays private until its last callback succeeds. */
template <class T>
struct pending_value {
    /** Partially decoded application value. */
    T value{};
    /** Pending conversion of that value. */
    [[no_unique_address]] read_state<T> reader{};
};

/** Append one complete element at a time, even for nested sequences. */
template <sequence T, bool Reuse>
struct read_state<T, Reuse> {
    /** Type staged for the next append. */
    using element = std::ranges::range_value_t<T const>;
    /** Destination for the next element. */
    wire::sequence_input<T, wire_binding, Reuse> item;
    /** Resumable state of the element. */
    std::optional<read_state<element, Reuse>> reader;
    /** Whether the opening marker has arrived. */
    bool open{};

    /** Consume one array event and publish only a completed element. */
    bool accept(T& out, input_step const& step, code& ec, bool prepared = false) {
        if (!open) {
            if (step.op != input_step::array_begin) {
                return reject(ec, errc::type_mismatch);
            }
            open = true;
            if (!prepared || Reuse) {
                item.begin(out);
            }
            return false;
        }
        if (!reader) {
            if (step.op == input_step::array_end) {
                item.finish(out);
                return true;
            }
            reader.emplace();
        }
        if (reader->accept(item.current(out), step, ec)) {
            item.publish(out, ec);
            reader.reset();
        }
        return false;
    }
};

/** Scalar readers need no persistent state beyond the member they fill. */
template <record T>
consteval bool scalar_members() {
    bool result = true;
    mp::mp_for_each<fields<T>>([&](auto d) {
        using member = std::remove_reference_t<decltype(std::declval<T&>().*d.pointer)>;
        result = result && wire_binding::leaf<member>;
    });
    return result;
}

/** A described row whose values all fit the scalar reader. */
template <class T>
concept scalar_record = record<T> && scalar_members<T>();

/** Route list events directly to the next scalar member of a described record.

    The parser already pairs each key with its value and validates nesting.
    One row position replaces the nested record reader and its active field variant.
    Wire still owns staging, slot reuse and checked insertion.
*/
template <sequence T, bool Reuse>
    requires scalar_record<std::ranges::range_value_t<T const>>
struct read_state<T, Reuse> {
    /** Names and member pointers in canonical order. */
    using layout = schema<std::ranges::range_value_t<T const>>;
    /** Destination for the next complete record. */
    wire::sequence_input<T, wire_binding, Reuse> item;
    /** Expected field in the current row. */
    std::size_t index{};
    /** The only collection levels in this schema. */
    enum class phase {
        /** Expect the list opener. */
        start,
        /** Expect another record or the end of the list. */
        list,
        /** Match keys and fill members until the dictionary closes. */
        row,
    };
    /** Current position within the sequence. */
    phase state{};

    /** Keep the same staging order as the general sequence reader on type errors. */
    bool mismatch(T& out, code& ec) {
        if (state == phase::list) {
            (void)item.current(out);
        }
        return reject(ec, errc::type_mismatch);
    }

    /** Let each callback select its operation before dispatching a scalar. */
    BOOST_FORCEINLINE bool accept(T& out, input_step const& step, code& ec, bool prepared = false) {
        using enum input_step::operation;
        if (step.op == array_begin) {
            if (state != phase::start) {
                return mismatch(out, ec);
            }
            state = phase::list;
            if (!prepared || Reuse) {
                item.begin(out);
            }
        } else if (step.op == array_end) {
            item.finish(out);
            return true;
        } else if (step.op == object_begin) {
            if (state != phase::list) {
                return reject(ec, errc::type_mismatch);
            }
            (void)item.current(out);
            state = phase::row;
            index = 0;
        } else if (step.op == object_end) {
            if (index != layout::count) {
                return reject(ec);
            }
            item.publish(out, ec);
            state = phase::list;
        } else if (step.op == key_size || step.op == key_part || step.op == key) {
            (void)match_key<layout>(index, step, ec);
        } else if (state != phase::row) {
            return mismatch(out, ec);
        } else if (layout::visit(item.current(out), index, [&](auto& member) {
                       using member_type = std::remove_reference_t<decltype(member)>;
                       return read_state<member_type, Reuse>{}.accept(member, step, ec);
                   })) {
            ++index;
        }
        return false;
    }
};

/** Check wire ordering independently of the destination's comparator. */
template <mapping T, bool Reuse>
struct read_state<T, Reuse> {
    /** Value staged for the current dynamic key. */
    std::optional<typename T::mapped_type> item;
    /** Conversion state of that value, discarded with it on completion. */
    std::optional<read_state<typename T::mapped_type, Reuse>> reader;
    /** Key assembled from the current fragments. */
    std::string current;
    /** Key of the last committed entry. */
    std::string previous;
    /** Whether the dictionary opener has arrived. */
    bool open{};
    /** Distinguish the first entry from a previous empty key. */
    bool have_previous{};

    /** Collect a key fragment, then check the order of a complete key and stage its value. */
    bool collect_key(T const& out, input_step const& step, code& ec) {
        if (!step.text.empty()) {
            current.append(step.text);
        }
        if (step.op == input_step::key) {
            if (have_previous && current <= previous) {
                return reject(ec, current == previous ? errc::duplicate_dictionary_key
                                                      : errc::unordered_dictionary_keys);
            }
            wire::stage_element(item, out);
            reader.emplace();
        }
        return false;
    }

    /** Match a dictionary marker, collect key bytes or advance the mapped value. */
    bool accept(T& out, input_step const& step, code& ec, bool prepared = false) {
        using enum input_step::operation;
        if (!open) {
            if (step.op != object_begin) {
                return reject(ec, errc::type_mismatch);
            }
            open = true;
            if (!prepared) {
                out.clear();
            }
        } else if (item && reader) {
            if (reader->accept(*item, step, ec)) {
                if (!detail::insert_entry(out, current, std::move(*item), ec)) {
                    return false;
                }
                previous.swap(current);
                have_previous = true;
                reader.reset();
                item.reset();
            }
        } else if (step.op == object_end) {
            return true;
        } else if (step.op == key_size) {
            current.clear();
        } else {
            return collect_key(out, step, ec);
        }
        return false;
    }
};

/** Drive a typed destination directly from named events, without building an index. */
template <destination T, bool Reuse = false>
class into_handler {
    static constexpr bool collection = mapping<T> || sequence<T>;
    T* out_;
    std::optional<std::conditional_t<collection || Reuse, read_state<T, Reuse>, pending_value<T>>>
        root_;
    bool done_{};

    BOOST_FORCEINLINE bool receive(input_step const& step, code& ec) {
        // on_document_begin engaged it before the parser delivers any other event.
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        auto& root = *root_;
        if constexpr (collection) {
            done_ = root.accept(*out_, step, ec, true);
        } else if constexpr (Reuse) {
            done_ = root.accept(*out_, step, ec);
        } else if (root.reader.accept(root.value, step, ec)) {
            done_ = detail::commit(*out_, std::move(root.value), ec);
        }
        return !ec;
    }

public:
    /** Require canonical lengths even in inspection mode. */
    static constexpr bool require_canonical_lengths = true;
    /** The grammar enforces the configured budgets at every level. */
    // The parentheses keep windows.h's max macro out.
    // NOLINTNEXTLINE(readability-redundant-parentheses)
    static constexpr auto max_array_size = (std::numeric_limits<std::size_t>::max)();
    /** Use the configured dictionary budget across different schemas. */
    static constexpr auto max_dictionary_size = max_array_size;
    /** Leave dynamic key sizes to the input budget. */
    static constexpr auto max_key_size = max_array_size;
    /** Leave byte string sizes to the input budget. */
    static constexpr auto max_bytes_size = max_array_size;
    /** Check the digit budget before narrowing to the target type. */
    static constexpr auto max_integer_digits = max_array_size;

    /** Borrow the destination across parser resets. */
    explicit into_handler(T* out) : out_(out) {}

    /** Discard partial conversion state and prepare a fresh destination. */
    bool on_document_begin(code& ec) {
        if (out_ == nullptr) {
            return reject(ec, errc::invalid_argument);
        }
        root_.emplace();
        done_ = false;
        if constexpr (!Reuse || !sequence<T>) {
            detail::start(*out_);
        }
        return true;
    }

    /** Require one fully decoded root. */
    bool on_document_end(code& ec) { return done_ || reject(ec); }

    /** Begin the sequence at the active position. */
    bool on_array_begin(code& ec) { return receive({input_step::array_begin}, ec); }

    /** Finish a sequence after its final element. */
    bool on_array_end(std::size_t /*unused*/, code& ec) {
        return receive({input_step::array_end}, ec);
    }

    /** Begin a record or dynamic map. */
    bool on_dictionary_begin(code& ec) { return receive({input_step::object_begin}, ec); }

    /** Verify the closing dictionary before publication. */
    bool on_dictionary_end(std::size_t /*unused*/, code& ec) {
        return receive({input_step::object_end}, ec);
    }

    /** Check the expected field size or begin a dynamic key. */
    bool on_key_size(std::size_t n, code& ec) { return receive({input_step::key_size, {}, n}, ec); }

    /** Consume a nonfinal key fragment. */
    bool on_key_part(byte_view b, std::size_t n, code& ec) {
        return receive({input_step::key_part, as_text(b), n}, ec);
    }

    /** Finish matching the key and select the destination. */
    bool on_key(byte_view b, std::size_t n, code& ec) {
        return receive({input_step::key, as_text(b), n}, ec);
    }

    /** Let the parser accumulate the decimal prefix for checked conversion. */
    bool on_integer_part(std::string_view /*unused*/, std::size_t /*unused*/, code& /*unused*/) {
        return true;
    }

    /** Preserve signed bits for the destination range check. */
    bool on_int64(std::int64_t n, std::string_view /*unused*/, std::size_t /*unused*/, code& ec) {
        return receive({input_step::signed_number, {}, static_cast<std::uint64_t>(n)}, ec);
    }

    /** Pass an unsigned value without narrowing. */
    bool on_uint64(std::uint64_t n, std::string_view /*unused*/, std::size_t /*unused*/, code& ec) {
        return receive({input_step::unsigned_number, {}, n}, ec);
    }

    /** Distinguish integer overflow from a mismatched field kind. */
    bool on_big_integer(std::string_view /*unused*/, std::size_t /*unused*/, code& ec) {
        return receive({input_step::overflow}, ec);
    }

    /** Prepare the string without allocating the announced length. */
    bool on_bytes_size(std::size_t /*unused*/, code& ec) {
        return receive({input_step::bytes_begin}, ec);
    }

    /** Copy a payload fragment before its input buffer expires. */
    bool on_bytes_part(byte_view b, std::size_t /*unused*/, code& ec) {
        return receive({input_step::bytes_part, as_text(b)}, ec);
    }

    /** Finish the byte string, including an empty string. */
    bool on_bytes(byte_view b, std::size_t /*unused*/, code& ec) {
        return receive({input_step::bytes, as_text(b)}, ec);
    }
};
}  // namespace webcpp::data_formats::bencode::adapters::detail

namespace webcpp::data_formats::bencode {
/** Incrementally map a Bencode document to an application type.

    Pass a non-null pointer to the destination after the parser options.
    The parser borrows it through reset and clears root sequences and maps at each document
    start. A write ends at the first root and reports the consumed prefix.
    Record keys must match the next required name. Maps accept strictly
    increasing binary keys. All lengths must be canonical.
    A failed insertion returns sink_error. No callback retains input bytes.
    @tparam T Writable scalar, described record, sequence or map.
*/
template <adapters::detail::destination T>
using parser_for = basic_parser<adapters::detail::into_handler<T>>;

namespace adapters::detail {

/** Read exactly one root into the destination supplied by Codecs. */
template <adapters::detail::destination T>
void read_complete(T& out, std::string_view input, boost::system::error_code& ec,
                   parse_options const& opts = {}) {
    if (opts.policy != parsing_mode::strict || opts.mode != framing::document) {
        ec = errc::invalid_argument;
        return;
    }
    basic_parser<into_handler<T, true>> p(opts, &out);
    auto const n = p.write_some(false, input.data(), input.size(), ec);
    if (!ec && n != input.size()) {
        ec = errc::trailing_data;
    }
    if (!ec && !p.done()) {
        ec = errc::incomplete_document;
    }
}

}  // namespace adapters::detail

}  // namespace webcpp::data_formats::bencode
#endif
