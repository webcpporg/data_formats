// Copyright (c) 2026 WebCpp.org
//
// Distributed under the Boost Software License, Version 1.0. (See
// accompanying file LICENSE_1_0.txt or copy at
// https://www.boost.org/LICENSE_1_0.txt)

// Usage: node run.mjs node|chrome|firefox on|off <program.js>.
// Playwright fulfills the entire page in memory. No server or CDN is required.
import assert from 'node:assert/strict'
import {createHash} from 'node:crypto'
import {existsSync, readFileSync, writeFileSync} from 'node:fs'
import {basename, dirname, join, resolve} from 'node:path'
import {fileURLToPath, pathToFileURL} from 'node:url'
import {chromium, firefox} from 'playwright'

const [engine, exceptions, file] = process.argv.slice(2)
assert.ok(['node', 'chrome', 'firefox'].includes(engine))
assert.ok(['on', 'off'].includes(exceptions) && file?.endsWith('.js'))
// Preserve the browser diagnostic samples in the build without exceptions.
const measuring = engine !== 'node' && exceptions === 'off'
const here = dirname(fileURLToPath(import.meta.url))
const program = resolve(file)
const binary = program.replace(/\.js$/, '.wasm')
const packages = JSON.parse(readFileSync(join(here, 'package.json'), 'utf8')).devDependencies
const origin = 'http://127.0.0.1'
const js = 'text/javascript'

async function loadPage(page) {
    const resources = new Map([
        ['/', ['text/html', '<!doctype html><meta charset=utf-8><title>CBOR tests</title>']],
        ['/compare.mjs', [js, readFileSync(join(here, 'compare.mjs'))]],
        ['/roundtrip.js', [js, readFileSync(program)]],
        ['/' + basename(binary), ['application/wasm', readFileSync(binary)]],
    ])
    await page.route('**/*', async route => {
        const url = new URL(route.request().url())
        if (url.origin !== origin) return route.abort()
        const path = url.pathname
        if (resources.has(path)) {
            const [contentType, body] = resources.get(path)
            return route.fulfill({contentType, body})
        }
        if (/^\/node_modules\/(cborg|cbor-x)\/(?:[A-Za-z0-9_-]+\/)*[A-Za-z0-9_-]+\.js$/.test(path)) {
            const source = join(here, path)
            if (existsSync(source)) return route.fulfill({contentType: js, path: source})
        }
        return route.fulfill({status: 404, body: 'Unexpected resource ' + path})
    })
    await page.goto(origin + '/')
}

// V8-specific estimate, not RSS. Collect before each reading and measure the
// heap and external ArrayBuffer backing storage of a retained batch together.
async function jsMemory(page, rows) {
    const session = await page.context().newCDPSession(page)
    const memory = async () => {
        await session.send('HeapProfiler.collectGarbage')
        const {usedSize, backingStorageSize} = await session.send('Runtime.getHeapUsage')
        assert.ok(Number.isFinite(backingStorageSize))
        return usedSize + backingStorageSize
    }
    for (const [input, row] of Object.entries(rows)) {
        row.jsRetainedSamples = {}
        for (const codec of ['cborg', 'cbor-x']) {
            const retain = count => page.evaluate(args => window.compare.retain(...args),
                [codec, input, count])
            const samples = []
            for (let n = 0; n < 5; ++n) {
                await retain(0)
                const before = await memory()
                await retain(64)
                samples.push(((await memory()) - before) / 64)
            }
            await retain(0)
            row.jsRetainedSamples[codec] = samples
        }
    }
}

function check(report) {
    assert.equal(report.exceptions, exceptions)
    assert.equal(report.acceptanceStatus, 0)
    assert.equal(report.acceptanceFixtures, 338)
    assert.deepEqual(report.examples,
        ['webauthn', 'jade', 'nestedTags', 'typedKeys', 'fullNegative', 'rawFloat'])
    assert.deepEqual(report.diagnostics,
        ['truncated', 'unexpectedBreak', 'invalidUtf8', 'trailingData', 'duplicateKey'])
    assert.deepEqual(Object.keys(report.rows), ['jade', 'integers', 'binary'])
    if (measuring) {
        for (const row of Object.values(report.rows)) {
            for (const codec of ['webcpp', 'cborg', 'cbor-x']) {
                assert.equal(row.timings[codec].milliseconds.length, 9)
                assert.ok(Number.isFinite(row.timings[codec].microseconds))
            }
        }
    }
}

async function nodeCheck() {
    const {run} = await import('./compare.mjs')
    const {default: createModule} = await import(pathToFileURL(program))
    const report = await run(createModule, exceptions, false)
    check(report)
    return {node: process.version, ...report}
}

async function browserCheck() {
    const isChrome = engine === 'chrome'
    const hint = isChrome ? 'Set CHROME to the Chrome executable.'
        : 'Set FIREFOX to an absolute Playwright Firefox executable path. '
            + (process.platform === 'darwin' ? 'On macOS use the verified Firefox 162.0.1 build.'
                : 'CI uses the build pinned by Playwright ' + packages.playwright + '.')
    const browser = await (isChrome ? chromium : firefox).launch({
        executablePath: isChrome ? process.env.CHROME : process.env.FIREFOX,
        channel: isChrome && !process.env.CHROME ? 'chrome' : undefined,
        headless: true,
        timeout: 30000,
    }).catch(cause => {
        throw new Error('CBOR browser tests could not start ' + engine + '. ' + hint, {cause})
    })
    try {
        const page = await browser.newPage()
        const errors = []
        page.on('pageerror', error => errors.push(error.message))
        page.on('console', msg => {
            if (msg.type() === 'error') errors.push(msg.text())
        })
        await loadPage(page)
        const report = await page.evaluate(async ({exceptions, measuring}) => {
            window.compare = await import('/compare.mjs')
            const {default: createModule} = await import('/roundtrip.js')
            return window.compare.run(createModule, exceptions, measuring)
        }, {exceptions, measuring})
        assert.match(report.agent, isChrome ? /Chrome\// : /Firefox\//)
        check(report)
        if (measuring && isChrome) await jsMemory(page, report.rows)
        assert.deepEqual(errors, [])
        return {browser: browser.version(), ...report}
    } finally {
        await browser.close()
    }
}

const result = engine === 'node' ? await nodeCheck() : await browserCheck()
const report = {
    engine, mode: measuring ? 'measure' : 'check',
    host: process.platform + '-' + process.arch,
    recorded: new Date().toISOString(), packages,
    wasmSha256: createHash('sha256').update(readFileSync(binary)).digest('hex'),
    workload: 'CBOR validation, owned Wire events and CBOR writing',
    ...result,
}
writeFileSync(program + '.report.json', JSON.stringify(report, null, 2) + '\n')
console.log(engine, result.browser ?? result.node, 'exceptions', exceptions,
    result.acceptanceFixtures, 'acceptance fixtures and Wire event checks passed')
if (measuring) console.log(JSON.stringify(report))
