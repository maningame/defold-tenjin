#!/usr/bin/env node
// Stand-in for track.tenjin.com/v0/purchase in tests: checks each S2S request against SPEC.md and writes it to
// a log, one JSON line each.
//
//   node tools/mock_s2s.js --port 8792 --log /var/tmp/tenjin-test/s2s.jsonl [--mode ok]
//     [--cert cert.pem --key key.pem]   HTTPS
//
// Modes: ok answers 200, error answers 500, a number answers with that status, hang reads the request and never
// answers, reset reads it and drops the connection, keepalive answers 200 (after an interim 100) and leaves the
// connection open, trickle sends one byte a second. The body of an error repeats the request, as a proxy may do.
// GET /control?mode=<mode> switches at run time.

const fs = require('fs')
const http = require('http')
const https = require('https')
const path = require('path')

const args = {}

for (let i = 2; i < process.argv.length; i += 2) {
  args[process.argv[i].replace(/^--/, '')] = process.argv[i + 1]
}

const port = Number(args.port || 8792)
const log = args.log || '/var/tmp/tenjin-test/s2s.jsonl'
let mode = args.mode || 'ok'

const REQUIRED = ['api_key', 'analytics_installation_id', 'advertising_id', 'bundle_id', 'platform', 'os_version',
  'sdk_version', 'product_id', 'price', 'quantity', 'currency']
const ORDER = ['api_key', 'analytics_installation_id', 'advertising_id', 'customer_user_id', 'bundle_id', 'platform',
  'os_version', 'app_version', 'sdk_version', 'product_id', 'price', 'quantity', 'currency', 'os_version_release',
  'locale', 'device_model']

fs.mkdirSync(path.dirname(log), { recursive: true })

function problems(req, url, body) {
  const found = []
  const keys = [...url.searchParams.keys()]

  if (req.method !== 'POST') found.push('method ' + req.method)
  if (url.pathname !== '/v0/purchase') found.push('path ' + url.pathname)
  if (body.length !== 0) found.push('body of ' + body.length + ' bytes')
  if (req.headers['content-length'] !== '0') found.push('content-length ' + req.headers['content-length'])
  if (keys.join(',') !== ORDER.join(',')) found.push('parameters ' + keys.join(','))

  for (const key of REQUIRED) {
    if (key !== 'advertising_id' && !url.searchParams.get(key)) found.push('empty ' + key)
  }

  if (url.searchParams.get('sdk_version') !== 'server') found.push('sdk_version')
  if (!/^[A-Z]{3}$/.test(url.searchParams.get('currency') || '')) found.push('currency')
  if (!/^\d+$/.test(url.searchParams.get('quantity') || '')) found.push('quantity')
  if (!(Number(url.searchParams.get('price')) >= 0)) found.push('price')
  return found
}

const onRequest = (req, res) => {
  const url = new URL(req.url, 'http://localhost')

  if (url.pathname === '/control') {
    mode = url.searchParams.get('mode') || mode
    res.end(mode)
    return
  }

  const chunks = []
  req.on('data', (chunk) => chunks.push(chunk))
  req.on('end', () => {
    const body = Buffer.concat(chunks)
    const params = Object.fromEntries(url.searchParams)
    const found = problems(req, url, body)
    const status = mode === 'ok' ? 200 : mode === 'error' ? 500 : Number(mode) || 0
    fs.appendFileSync(log, JSON.stringify({ mode, status, params, problems: found }) + '\n')

    if (mode === 'hang') return

    if (mode === 'reset') {
      req.socket.destroy()
      return
    }

    if (mode === 'keepalive') {
      req.socket.write('HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok')
      return
    }

    if (mode === 'trickle') {
      req.socket.write('HTTP/1.1 ')
      const timer = setInterval(() => req.socket.write('x'), 1000)
      req.socket.on('error', () => {})
      req.socket.on('close', () => clearInterval(timer))
      return
    }

    res.writeHead(status, { 'Content-Type': 'application/json', Connection: 'close' })
    res.end(status === 200 ? '{"code":200}' : JSON.stringify({ error: 'mock', request: req.url }))
  })
}

const server = args.cert
  ? https.createServer({ cert: fs.readFileSync(args.cert), key: fs.readFileSync(args.key) }, onRequest)
  : http.createServer(onRequest)

server.keepAliveTimeout = 0
server.listen(port, '127.0.0.1')
