// screen.ts - draws a market: the book, the trades, the prices and what the engine printed.

import { FILE, type ErrorLog } from './errors'
import type { Difference, Score } from './feed'
import { dollars, type Level, type Market, type Order, type Side } from './market'

export function el<T extends Element = HTMLElement>(id: string): T {
  const found = document.getElementById(id)
  if (!found) throw new Error('the page has no #' + id)
  return found as unknown as T
}

export interface Line { text: string; kind: string }

/** What the amounts are in, and how they are written. */
export interface Unit { name: string; amount: (n: number) => string }
export const SHARES: Unit = { name: 'Shares', amount: n => n.toLocaleString('en-US') }
let unit = SHARES

const LEVELS = 10
const ROWS = 60
const POINTS = 400
const SVG = 'http://www.w3.org/2000/svg'
const count = (n: number) => n.toLocaleString('en-US')

/** Makes the rows that are not there yet, and writes the cells: cheaper than new rows each time. */
function fillRows(id: string, rows: string[][], after?: (row: HTMLTableRowElement, i: number) => void) {
  const body = el<HTMLTableElement>(id).tBodies[0]
  while (body.rows.length > rows.length) body.deleteRow(-1)
  rows.forEach((cells, i) => {
    const row = body.rows[i] ?? body.insertRow()
    cells.forEach((text, c) => {
      const cell = row.cells[c] ?? row.insertCell()
      if (cell.textContent !== text) cell.textContent = text
    })
    after?.(row, i)
  })
}

function drawSide(id: string, side: Side, levels: Level[], most: number) {
  const rows = Array.from({ length: LEVELS }, (_, i) => {
    const level = levels[i]
    const cells = level ? [unit.amount(level.qty), dollars(level.price)] : ['', '']
    return side === 'buy' ? cells : cells.reverse()
  })
  fillRows(id, rows, (row, i) => {
    const level = levels[i]
    row.style.setProperty('--part', level ? Math.max(2, level.qty / most * 100) + '%' : '0%')
    row.title = level ? level.orders + (level.orders === 1 ? ' order' : ' orders') : ''
  })
}

function drawSpread(buy?: Level, sell?: Level) {
  let text = 'No orders are waiting'
  if (buy && sell) {
    const gap = sell.price - buy.price
    text = gap > 0 ? 'Spread ' + dollars(gap) : 'Prices overlap: these trade when the market opens'
  } else if (buy) text = 'No sellers are waiting'
  else if (sell) text = 'No buyers are waiting'
  el('spread').textContent = text
}

function add(parent: Element, tag: string, set: Record<string, string | number>, text?: string) {
  const made = document.createElementNS(SVG, tag)
  for (const [name, value] of Object.entries(set)) made.setAttribute(name, String(value))
  if (text !== undefined) made.textContent = text
  parent.append(made)
}

function drawChart(market: Market) {
  const chart = el<SVGSVGElement>('chart')
  const prices = market.trades.slice(-POINTS).map(t => t.price)
  const width = chart.clientWidth || 300
  const height = chart.clientHeight || 200
  chart.replaceChildren()
  chart.setAttribute('viewBox', '0 0 ' + width + ' ' + height)
  if (prices.length === 0) {
    const why = market.isOpen ? ['No trades yet'] : ['Market closed:', 'collecting orders until it opens']
    chart.setAttribute('aria-label', why.join(' '))
    why.forEach((text, i) => add(chart, 'text', { x: width / 2, y: height / 2 + i * 18, 'text-anchor': 'middle', class: 'why' }, text))
    return
  }
  const low = Math.min(...prices)
  const high = Math.max(...prices)
  chart.setAttribute('aria-label', prices.length + ' trades, from ' + dollars(low) + ' to ' + dollars(high) + ', the last at ' + dollars(market.last))
  const right = width - 58
  const x = (i: number) => prices.length === 1 ? right : i / (prices.length - 1) * right
  const y = (price: number) => high === low ? height / 2 : 10 + (high - price) / (high - low) * (height - 20)
  for (const price of high === low ? [high] : [high, low]) {
    add(chart, 'line', { x1: 0, x2: right, y1: y(price), y2: y(price) })
    add(chart, 'text', { x: right + 9, y: y(price) + 4 }, dollars(price))
  }
  // a price holds until the next trade
  add(chart, 'path', { d: prices.map((p, i) => i === 0 ? 'M' + x(0) + ' ' + y(p) : 'H' + x(i).toFixed(1) + 'V' + y(p).toFixed(1)).join('') })
  add(chart, 'circle', { cx: x(prices.length - 1), cy: y(market.last), r: 3.5 })
}

/** Draws the person's own waiting orders, each with a button to cancel it. */
export function drawMine(orders: Order[]) {
  const list = el('mine')
  const now = orders.map(o => o.id + ' ' + o.qty).join()
  if (list.dataset.now === now) return // the button under the pointer stays
  list.dataset.now = now
  list.replaceChildren(...orders.map(order => {
    const item = document.createElement('li')
    const button = Object.assign(document.createElement('button'), { type: 'button', value: String(order.id), textContent: 'Cancel' })
    button.setAttribute('aria-label', 'Cancel order ' + order.id)
    const side = Object.assign(document.createElement('b'), { textContent: order.side === 'buy' ? 'Buy' : 'Sell', className: order.side })
    item.append('#' + order.id + ' ', side, ' ' + count(order.qty) + ' at ' + dollars(order.price), button)
    return item
  }))
  if (orders.length === 0) list.append(Object.assign(document.createElement('li'), { textContent: 'None are waiting.', className: 'none' }))
}

/** A trade that differs: its line opens what happened to the two orders. */
function drawDifference(difference: Difference): HTMLElement {
  const make = <K extends keyof HTMLElementTagNameMap>(tag: K, textContent: string) => Object.assign(document.createElement(tag), { textContent })
  const item = document.createElement('li')
  const details = document.createElement('details')
  const copier = (label: string, text: string) => {
    const button = Object.assign(make('button', label), { type: 'button' })
    button.onclick = () => {
      // not navigator.clipboard, which a page in a frame may not use
      const area = Object.assign(document.createElement('textarea'), { value: text, readOnly: true, rows: 9 })
      button.after(area)
      area.select()
      const copied = document.execCommand('copy')
      button.textContent = copied ? 'Copied' : 'Copy it from here'
      if (copied) { area.remove(); button.focus() } else button.disabled = true
    }
    return button
  }
  details.append(make('summary', difference.text), make('pre', difference.history), copier('Copy', difference.history))
  if (difference.test) details.append(copier('Copy as a test', difference.test))
  item.append(details)
  return item
}

const drawn = new Map<Difference, HTMLElement>()

/** Draws those of the list, the latest first. The ones that are there stay as they are, open or not. */
function drawDifferences(now: Difference[]) {
  const still = new Set(now)
  for (const [difference, item] of drawn) if (!still.has(difference)) { item.remove(); drawn.delete(difference) }
  const fresh = now.filter(difference => !drawn.has(difference))
  fresh.forEach(difference => drawn.set(difference, drawDifference(difference)))
  el('differences').prepend(...fresh.map(difference => drawn.get(difference)!))
}

/** Draws what is in the error log, and all that is not yet: that stays on the page until it is. */
export function drawLog({ saved, waiting, latest, why, loose }: ErrorLog) {
  const all = saved + waiting.length
  const line = el('logged')
  line.hidden = all === 0
  line.className = why ? 'unsaved' : ''
  line.textContent = count(all) + (all === 1 ? ' trade differs' : ' trades differ') + ' since this page opened. ' +
    (waiting.length === 0 ? (all === 1 ? 'It is' : 'All are') + ' in ' + FILE + '. The latest:'
      : count(saved) + ' in ' + FILE + ', ' + count(waiting.length) + ' not saved yet' + (why ? ': ' + why + '. Trying again.' : '.') +
        (loose > 0 ? ' ' + count(loose) + ' would be lost if this page closed now.' : ''))
  drawDifferences(waiting.length > 0 ? waiting.slice().reverse() : latest ? [latest] : [])
}

/** Draws how well the engine agrees with the exchange. */
export function drawScore(score: Score, state: string) {
  const all = score.agree + score.differ
  el('score').textContent = all === 0 ? '–' : count(score.agree) + ' of ' + count(all)
  el('score').className = score.differ > 0 ? 'differ' : ''
  el('given').textContent = count(score.orders) + ' orders given to the engine' + (score.moved > 0 ? ' · ' + count(score.moved) + ' trades in another order' : '') + (score.open > 0 ? ' · ' + count(score.open) + ' trades not compared' : '')
  el('state').textContent = state
}

/** Draws it all. lines are what the engine printed, the last one last. */
export function draw(market: Market, lines: Line[], inUnit = SHARES) {
  if (unit !== inUnit) {
    unit = inUnit
    document.querySelectorAll('[data-unit]').forEach(name => { name.textContent = unit.name })
  }
  const session = el('session')
  session.textContent = market.isOpen ? 'Open' : 'Closed'
  session.className = market.isOpen ? 'open' : 'closed'
  el('last').textContent = market.last ? dollars(market.last) : '–'
  const change = market.last - market.first
  el('change').textContent = market.tradeCount > 1 ? (change < 0 ? '−' : '+') + dollars(Math.abs(change)) + ' since the first' : ''
  el('volume').textContent = unit.amount(market.volume)
  el('count').textContent = count(market.tradeCount)
  el('resting').textContent = count(market.orders.size) + (market.orders.size === 1 ? ' order' : ' orders')

  const buys = market.levels('buy', LEVELS)
  const sells = market.levels('sell', LEVELS)
  const most = Math.max(1, ...buys.concat(sells).map(level => level.qty))
  drawSide('buys', 'buy', buys, most)
  drawSide('sells', 'sell', sells, most)
  drawSpread(buys[0], sells[0])
  drawChart(market)

  fillRows('trades', market.trades.slice(-ROWS).reverse().map(t => [dollars(t.price), unit.amount(t.qty), '#' + t.buy, '#' + t.sell]))

  const list = el('results')
  const shown = lines.slice(-ROWS).reverse()
  while (list.children.length > shown.length) list.lastElementChild!.remove()
  shown.forEach((line, i) => {
    const item = list.children[i] ?? list.appendChild(document.createElement('li'))
    if (item.textContent !== line.text) item.textContent = line.text
    if (item.className !== line.kind) item.className = line.kind
  })
}
