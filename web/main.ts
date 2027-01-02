// main.ts - the page: trades live on the C++ engine, or replays what a run of it printed.

import './style.css'
import sample from './sample.txt?raw'
import { Engine } from './engine'
import { ErrorLog, send } from './errors'
import { Connection, Mirror, newScore, UNITS, type State } from './feed'
import { dollars, Market, readLine, type Result } from './market'
import { draw, drawLog, drawMine, drawScore, el, type Line, type Unit } from './screen'

interface Step extends Line { result: Result }

const stepsOf = (text: string): Step[] => text.split('\n').flatMap(line => {
  const result = readLine(line)
  return result ? [{ text: line.trimEnd(), kind: result.kind, result }] : []
})
const input = (id: string) => el<HTMLInputElement>(id)
const speedOf = (id: string) => Number(el<HTMLSelectElement>(id).value)

function note(text: string) {
  el('note').textContent = text
  el('note').hidden = text === ''
}

let latest = 0 // only one thing runs at a time, also when it is stopped and started within a frame

/** Calls work with how many things are due, at a rate a second, for as long as it gives true. */
function every(rate: () => number, work: (due: number) => boolean) {
  let before = performance.now()
  let owed = 0
  const mine = ++latest
  const frame = (now: number) => {
    if (mine !== latest) return
    // a page that was hidden does not catch up all at once
    owed += Math.min(0.25, (now - before) / 1000) * rate()
    before = now
    const due = Math.floor(owed)
    owed -= due
    if (work(due)) requestAnimationFrame(frame)
  }
  requestAnimationFrame(frame)
}

// ---- Replay ----

const replay = {
  steps: [] as Step[],
  at: 0, // how many steps have happened
  market: new Market(),
  playing: false,

  show() {
    draw(this.market, this.steps.slice(Math.max(0, this.at - 60), this.at))
    input('at').value = String(this.at)
    el('place').textContent = this.at + ' of ' + this.steps.length
    el('play').textContent = this.playing ? 'Pause' : this.at === this.steps.length && this.at > 0 ? 'Again' : 'Play'
    el<HTMLButtonElement>('back').disabled = this.at === 0
    el<HTMLButtonElement>('next').disabled = this.at === this.steps.length
  },

  goTo(place: number) {
    place = Math.max(0, Math.min(this.steps.length, place))
    if (place < this.at) { this.market = new Market(); this.at = 0 } // there is no way back but from the start
    while (this.at < place) this.market.apply(this.steps[this.at++].result)
  },

  /** Goes to a place, and stays there. */
  stopAt(place: number) {
    this.playing = false
    this.goTo(place)
    this.show()
  },

  play() {
    if (this.at === this.steps.length) this.goTo(0)
    this.playing = true
    this.show()
    every(() => speedOf('speed'), due => {
      if (!this.playing) return false
      if (due > 0) {
        this.goTo(this.at + due)
        if (this.at === this.steps.length) this.playing = false
        this.show()
      }
      return this.playing
    })
  },

  load(text: string): boolean {
    const found = stepsOf(text)
    if (found.length === 0) return false
    this.steps = found
    input('at').max = String(found.length)
    this.stopAt(0)
    return true
  },
}

el('play').onclick = () => replay.playing ? replay.stopAt(replay.at) : replay.play()
el('back').onclick = () => replay.stopAt(replay.at - 1)
el('next').onclick = () => replay.stopAt(replay.at + 1)
input('at').oninput = () => replay.stopAt(Number(input('at').value))

const loader = el<HTMLDialogElement>('loader')
el('load').onclick = () => { replay.stopAt(replay.at); el('wrong').textContent = ''; loader.showModal() }
loader.querySelector('form')!.onsubmit = event => {
  const choice = (event.submitter as HTMLButtonElement | null)?.value
  if (choice === 'example') replay.load(sample)
  if (choice === 'use' && !replay.load(el<HTMLTextAreaElement>('pasted').value)) {
    event.preventDefault()
    el('wrong').textContent = 'No results in this text. They start with a number, such as #1 order 1: sell 150 at 10.00.'
  }
}

// ---- Live ----

const CROWD = 2000 // waiting orders at which the random traders cancel more than they add

const live = {
  engine: null as Engine | null,
  market: new Market(),
  lines: [] as Line[],
  mine: new Set<number>(),
  theirs: [] as number[],
  trading: false, // the random traders
  middle: 10000,

  show() {
    draw(this.market, this.lines)
    for (const id of this.mine) {
      if (this.market.orders.has(id)) continue
      this.mine.delete(id)
      note('Order ' + id + ' has traded in full.')
    }
    drawMine(Array.from(this.mine, id => this.market.orders.get(id)!))
    el('gate').textContent = this.market.isOpen ? 'Close market' : 'Open market'
    el('traders').textContent = this.trading ? 'Stop random traders' : 'Start random traders'
  },

  /** Runs commands on the engine, and takes in what it prints. */
  send(commands: string): Step[] {
    if (!this.engine) return []
    try {
      const steps = stepsOf(this.engine.run(commands))
      steps.forEach(step => this.market.apply(step.result))
      this.lines = this.lines.concat(steps).slice(-60)
      return steps
    } catch (problem) {
      this.trading = false
      this.engine = null
      note('The engine stopped: ' + (problem as Error).message + '. Start a new day to go on.')
      return []
    }
  },

  /** Begins a new day. One at a time: its button is off until the engine is there. */
  async begin() {
    const button = el<HTMLButtonElement>('fresh')
    button.disabled = true
    try {
      await this.newDay()
    } catch (problem) {
      note('The engine did not start: ' + (problem as Error).message)
    } finally {
      button.disabled = false
    }
  },

  async newDay() {
    this.engine = await Engine.load()
    this.market = new Market()
    this.lines = []
    this.mine.clear()
    this.theirs = []
    this.middle = 10000
    note('')
    // orders from before the market opens, which trade in its auction
    this.send(Array.from({ length: 60 }, () => this.randomOrder()).join('\n') + '\nOPEN\n')
    if (mode === 'live') this.show()
  },

  /** One command of a random trader: near a price that wanders. */
  randomOrder(): string {
    const pick = (from: number, to: number) => from + Math.floor(Math.random() * (to - from + 1))
    const crowded = this.market.orders.size > CROWD
    if (this.theirs.length > 0 && Math.random() < (crowded ? 0.6 : 0.15)) {
      const i = pick(0, this.theirs.length - 1)
      const id = this.theirs[i]
      this.theirs[i] = this.theirs[this.theirs.length - 1]
      this.theirs.pop()
      if (this.market.orders.has(id)) return 'CANCEL ' + id
    }
    this.middle = Math.max(1000, this.middle + pick(-2, 2))
    const buys = Math.random() < 0.5
    const price = this.middle + pick(-40, 40) + (buys ? -12 : 12)
    return (buys ? 'BUY ' : 'SELL ') + pick(1, 200) + ' ' + dollars(price) + (Math.random() < 0.15 ? ' IMMEDIATE' : '')
  },

  trade() {
    this.trading = true
    this.show()
    every(() => speedOf('rate'), due => {
      if (!this.trading || mode !== 'live') return this.trading = false
      if (due > 0) {
        for (const step of this.send(Array.from({ length: due }, () => this.randomOrder()).join('\n'))) {
          if (step.result.kind === 'order') this.theirs.push(step.result.id)
        }
        // Most of these have traded by now. Without them a cancel finds an order that waits, so that CROWD holds.
        if (this.theirs.length > 2 * this.market.orders.size + 100) this.theirs = this.theirs.filter(id => this.market.orders.has(id))
        this.show()
      }
      return this.trading
    })
  },

  cancel(id: number) {
    const first = this.send('CANCEL ' + id)[0]?.result // none if the engine stopped, which send says
    if (first?.kind === 'cancel') { this.mine.delete(id); note('Order ' + id + ' is cancelled.') }
    if (first?.kind === 'reject') note('Order ' + id + ' was not cancelled: ' + first.why + '.')
    this.show()
  },

  place(side: string) {
    const steps = this.send([side, input('shares').value.trim(), input('limit').value.trim(), input('now').checked ? 'IMMEDIATE' : ''].join(' '))
    const first = steps[0]?.result
    if (first?.kind === 'reject') note('The engine rejected this order: ' + first.why + '.')
    if (first?.kind === 'order') {
      if (this.market.orders.has(first.id)) this.mine.add(first.id)
      const traded = steps.reduce((sum, s) => sum + (s.result.kind === 'trade' ? s.result.qty : 0), 0)
      const left = first.qty - traded
      note('Order ' + first.id + ': ' + [traded ? traded + ' traded' : '', left ? left + (first.immediate ? ' cancelled' : ' waiting') : ''].filter(Boolean).join(', ') + '.')
    }
    this.show()
  },
}

el<HTMLFormElement>('order').onsubmit = event => {
  event.preventDefault()
  live.place((event.submitter as HTMLButtonElement | null)?.value ?? 'BUY')
}
el('gate').onclick = () => { live.send(live.market.isOpen ? 'CLOSE' : 'OPEN'); live.show() }
el('traders').onclick = () => { if (live.trading) { live.trading = false; live.show() } else live.trade() }
el('fresh').onclick = () => { live.trading = false; void live.begin() }
el('mine').onclick = event => {
  const id = (event.target as HTMLElement).closest('button')?.value
  if (id) live.cancel(Number(id))
}

// ---- Market feed ----

const BITCOIN: Unit = { name: 'Bitcoin', amount: n => (n / UNITS).toFixed(n > 0 && n < 10000 ? 8 : 4) }
const STATES: Record<State, string> = { connecting: 'Connecting …', live: 'Connected', waiting: 'Not connected', off: 'Disconnected' }

const storage = () => { try { return localStorage } catch { return null } }
const errors = new ErrorLog(send, storage(), () => drawLog(errors))
drawLog(errors)

const feed = {
  engine: null as Engine | null,
  second: null as Engine | null, // only to replay what differs
  mirror: null as Mirror | null,
  market: new Market(),
  lines: [] as Line[],
  score: newScore(),
  state: 'off' as State,
  why: '',
  begun: 0,

  link: new Connection({
    // also in a tab that is not in front, where the browser draws no frames
    state(state, why) {
      if (state !== 'live') {
        feed.mirror?.end()
        feed.mirror = null
      }
      feed.state = state
      feed.why = why ? ': ' + why + '. Trying again …' : ''
      if (mode === 'feed') feed.show()
    },
    begin(book) {
      feed.engine!.restart()
      feed.market = new Market()
      feed.begun = Date.now()
      feed.mirror = new Mirror(feed.engine!, feed.score, text => {
        const steps = stepsOf(text)
        steps.forEach(step => feed.market.apply(step.result))
        feed.lines = feed.lines.concat(steps.slice(-60)).slice(-60)
      }, () => {
        if (!feed.second) throw new Error('the second engine did not start')
        feed.second.restart()
        return feed.second
      })
      feed.mirror.begin(book)
    },
    event(event, data) {
      try {
        const before = feed.score.differ
        feed.mirror!.take(event, data)
        for (const difference of feed.score.differences.splice(0).reverse()) {
          errors.add(difference)
          console.info(difference.history + '\n\n' + difference.test)
        }
        // After a difference the two books are no longer the same, so begin again with that of the exchange.
        if (feed.score.differ > before && Date.now() - feed.begun > 10000) feed.link.open()
      } catch (problem) {
        feed.link.close()
        note('The engine stopped: ' + (problem as Error).message + '.')
      }
    },
  }),

  show() {
    draw(this.market, this.lines, BITCOIN)
    drawScore(this.score, STATES[this.state] + this.why)
    el('plug').textContent = this.state === 'off' ? 'Connect' : 'Disconnect'
  },

  async start() {
    this.score = newScore()
    this.lines = []
    try {
      this.engine ??= await Engine.load()
    } catch (problem) {
      note('The engine did not start: ' + (problem as Error).message)
      return
    }
    this.second ??= await Engine.load().catch(() => null)
    if (mode !== 'feed') return
    note('')
    this.link.open()
    every(() => 0, () => {
      if (mode !== 'feed') return false
      this.show()
      return true
    })
  },
}
el('plug').onclick = () => { if (feed.state === 'off') void feed.start(); else feed.link.close() }

// ---- All ----

type Mode = 'live' | 'replay' | 'feed'
let mode: Mode = 'live'
const shown = () => ({ live, replay, feed })[mode]

function change(to: Mode) {
  if (mode === 'feed') feed.link.close()
  mode = to
  live.trading = false
  replay.playing = false
  note('')
  for (const name of ['live', 'replay', 'feed'] as const) el('to-' + name).setAttribute('aria-pressed', String(name === to))
  document.querySelectorAll<HTMLElement>('[data-mode]').forEach(part => { part.hidden = part.dataset.mode !== to })
  shown().show()
  if (to === 'feed') void feed.start()
}
el('to-live').onclick = () => change('live')
el('to-replay').onclick = () => change('replay')
el('to-feed').onclick = () => { if (mode !== 'feed') change('feed') }
new ResizeObserver(() => shown().show()).observe(el('chart').parentElement!)

replay.load(sample)
change('live')
void live.begin()
