// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Browser entry points only. In particular, do not import cbor-x/node-index.js.
import * as cborg from './node_modules/cborg/cborg.js'
import {Encoder, isNativeAccelerationEnabled} from './node_modules/cbor-x/index.js'

function check(ok, message) {
    if (!ok) throw new Error(message)
}

function hex(s) {
    return Uint8Array.from(s.match(/../g), pair => Number.parseInt(pair, 16))
}

function equal(bytes, expected) {
    return bytes.length === expected.length && bytes.every((byte, i) => byte === expected[i])
}

// Independent, preferred encodings of a 1,024-element array and a 64 KiB byte string.
function fixtures() {
    const integers = [0x99, 4, 0]
    for (let n = 0; n !== 1024; ++n) {
        if (n < 24) integers.push(n)
        else if (n < 256) integers.push(0x18, n)
        else integers.push(0x19, n >> 8, n & 255)
    }
    const binary = new Uint8Array(65536 + 5)
    binary.set([0x5a, 0, 1, 0, 0])
    for (let i = 0; i !== 65536; ++i) binary[5 + i] = i & 255
    return {integers: Uint8Array.from(integers), binary}
}

// WebAuthn Level 3, section 6.5.1.1. Public EC2 credential key example.
// Jade request uses a synthetic script with a zero byte and a non-UTF-8 octet.
const examples = {
    webauthn: hex('a5010203262001215820'
        + '65eda5a12577c2bae829437fe338701a10aaa375e1bb5b5de108de439c08551d'
        + '2258201e52ed75701163f7f9e40ddf9f341b3dc9ba860af7e0ca7ca7e9eecd0084d19c'),
    jade: hex('a362696463333635666d6574686f64706765745f626c696e64696e675f6b6579'
        + '66706172616d73a166736372697074560014' + '00'.repeat(19) + 'ff'),
    nestedTags: hex('d9d9f7d9ea604300ff01'),
    typedKeys: hex('a2014100613141ff'),
    fullNegative: hex('3bffffffffffffffff'),
    rawFloat: hex('f97d01'),
}
const malformed = {
    truncated: ['820118', 1],
    unexpectedBreak: ['ff', 3],
    invalidUtf8: ['61ff', 7],
    trailingData: ['0102', 8],
    duplicateKey: ['a2616101616102', 12],
}

const data = {jade: examples.jade, ...fixtures()}
const x = new Encoder({
    useRecords: false, variableMapSize: true, copyBuffers: true, tagUint8Array: false,
})
const js = {
    cborg,
    'cbor-x': {decode: bytes => x.decode(bytes), encode: value => x.encode(value)},
}
let held
export function retain(codec, input, count) {
    held = Array.from({length: count}, () => js[codec].decode(data[input]))
    if (input !== 'integers' && count >= 2) {
        const bytes = item => input === 'jade' ? item.params.script : item
        check(bytes(held[0]).buffer !== data[input].buffer
            && bytes(held[0]).buffer !== bytes(held[1]).buffer,
            codec + ': byte strings must be owned')
    }
}

function sample(fn, iterations) {
    let total = 0
    const begin = performance.now()
    for (let i = 0; i !== iterations; ++i) total += fn()
    return {elapsed: performance.now() - begin, total}
}

function measure(operations, length) {
    const entries = Object.entries(operations).map(([codec, fn]) => {
        // Double batches until the clock covers at least 40 ms of warmed work.
        let iterations = 1
        while (sample(fn, iterations).elapsed < 40) {
            iterations *= 2
            check(iterations <= 2 ** 22, 'timer never progressed')
        }
        return {codec, fn, iterations, milliseconds: []}
    })
    for (let round = 0; round < 9; ++round) {
        for (const row of entries) {
            const {elapsed, total} = sample(row.fn, row.iterations)
            check(total === length * row.iterations && elapsed > 0, row.codec + ': invalid sample')
            row.milliseconds.push(elapsed)
        }
        entries.push(entries.shift())
    }
    return Object.fromEntries(entries.map(({codec, iterations, milliseconds}) => {
        const median = [...milliseconds].sort((a, b) => a - b)[4]
        return [codec, {iterations, milliseconds, microseconds: median * 1000 / iterations}]
    }))
}

export async function run(createModule, exceptions, measuring) {
    check(!isNativeAccelerationEnabled, 'expected the JavaScript implementation of cbor-x')
    const messages = []
    const wasm = await createModule({print: s => messages.push(s), printErr: s => messages.push(s)})
    check(wasm._exceptions_enabled() === Number(exceptions === 'on'), 'wrong exception mode')
    const status = wasm._main(0, 0)
    check(status === 0, 'CBOR acceptance program failed: ' + messages.join('\n'))
    const capacity = data.binary.length
    const source = wasm._malloc(capacity)
    const target = wasm._malloc(capacity)
    check(source && target, 'could not allocate browser fixture buffers')
    const verify = (name, bytes) => {
        wasm.HEAPU8.set(bytes, source)
        wasm.HEAPU8.fill(0xa5, target, target + bytes.length)
        check(wasm._roundtrip(source, bytes.length, target, bytes.length - 1, 0) === 0
            && wasm.HEAPU8.subarray(target, target + bytes.length).every(b => b === 0xa5),
            name + ': short output buffer was accepted or modified')
        const n = wasm._roundtrip(source, bytes.length, target, bytes.length, 1)
        check(n === bytes.length && equal(wasm.HEAPU8.subarray(target, target + n), bytes),
            name + ': WebCPP changed the input, returned ' + n)
        check(wasm.HEAPU8.subarray(source, source + bytes.length).every(b => b === 0),
            name + ': source was not overwritten after decoding')
        wasm.HEAPU8.set(bytes, source)
    }
    const rows = {}
    try {
        for (const [name, bytes] of Object.entries(examples)) verify(name, bytes)
        for (const [name, [encoded, code]] of Object.entries(malformed)) {
            const bytes = hex(encoded)
            wasm.HEAPU8.set(bytes, source)
            check(wasm._roundtrip(source, bytes.length, target, capacity, 0) === -code,
                name + ': wrong rejection')
        }
        for (const [name, bytes] of Object.entries(data)) {
            const operations = {webcpp: () => wasm._roundtrip(source, bytes.length, 0, 0, 0)}
            const compare = () => {
                verify(name, bytes)
                for (const [codec, impl] of Object.entries(js)) {
                    const result = impl.encode(impl.decode(bytes))
                    check(equal(result, bytes), name + ': ' + codec + ' changed the input')
                }
            }
            compare()
            for (const codec of Object.keys(js)) {
                retain(codec, name, 2)
                retain(codec, name, 0)
            }
            for (const [codec, impl] of Object.entries(js))
                operations[codec] = () => impl.encode(impl.decode(bytes)).length
            const timings = measuring ? measure(operations, bytes.length) : undefined
            compare()
            const retained = measuring ? wasm._retained(source, bytes.length, 64) / 64 : undefined
            if (measuring) check(retained > 0, 'no live objects in wasm allocation measurement')
            rows[name] = {bytes: bytes.length, timings, wasmRetainedBytes: retained}
        }
    } finally {
        wasm._free(target)
        wasm._free(source)
    }
    return {agent: navigator.userAgent, exceptions, acceptanceStatus: status,
        acceptanceFixtures: wasm._fixture_count(), examples: Object.keys(examples),
        diagnostics: Object.keys(malformed), rows}
}
