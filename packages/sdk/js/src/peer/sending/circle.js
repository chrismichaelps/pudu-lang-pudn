// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Devices that see each other wherever they are. One keeps the circle and says who is there. What is
// sent goes from one device to the other, never through the one that keeps the circle.

import { Emitter } from '../../content/emitter.js';
import { PudnError } from '../../content/problem.js';
import { createCode, readCode, showCode } from '../../format/invite/code.js';
import { formatInvite, parseInvite } from '../../format/invite/link.js';
import { placeOf } from '../../format/invite/root.js';
import { deviceId, ELSEWHERE, guessKind, kindOf, markOf, MAX_DEVICES, readDevice, tellDevice } from './device.js';
import { greetCaller, greetHost } from './greeting.js';
import { openPlace, visitPlace } from './meeting.js';
import { Place } from './place.js';

const WAY = 'meet';
const PULSE_MS = 5000;
const ROSTER_MS = 200;
const MISPLACED = 'This is a circle of devices. Join it to send.';

/**
 * A circle of devices. Emits `change` when a device comes or goes, `guest` when one of them sends
 * something here, and `end` when the circle is over.
 */
export class Circle extends Emitter {
  #runtime;
  #place;
  #terms;
  #inbox = null;
  #self = null;
  #over = new AbortController();
  #visit = new AbortController();
  #members = new Map();
  #telling = null;
  #sends = new Set();
  #page = undefined;
  #keeping = false;

  constructor(runtime, { name = '', device = guessKind(), relays = [], takeUpTo = null }) {
    super();
    this.#runtime = runtime;
    this.#place = new Place(runtime);
    this.#terms = { name, device: kindOf(device), relays: [...relays], takeUpTo };
    this.state = 'calling';
    this.devices = [];
    this.unreachable = 0;
  }

  /** What came in, newest first. */
  get guests() { return this.#inbox?.guests ?? []; }

  /** The id under which the others see this device. */
  get id() { return this.#self?.id ?? ''; }

  /** What to show beside the name of this device when another one has the same. */
  get mark() { return this.#self ? markOf(this.#self, this.devices) : ''; }

  /** What the others take this device for. */
  get device() { return this.#terms.device; }

  #set(state) {
    if (this.state === 'closed' || this.state === state) return;
    this.state = state;
    if (state !== 'here') this.#show([]);
    this.emit('change', this);
  }

  #show(devices, unreachable = 0) {
    const all = [this.#self, ...devices].filter(Boolean);
    this.devices = devices.map((device) => ({ ...device, mark: markOf(device, all) }));
    this.unreachable = unreachable;
  }

  /** Every visit has an address of its own, which ends with the visit. */
  async #settle() {
    const { name, device, relays, takeUpTo } = this.#terms;
    this.#inbox = await openPlace(this.#runtime, { name, relays, takeUpTo, uses: 0, seconds: 0 });
    this.#inbox.on('guest', (guest) => this.emit('guest', guest));
    const code = readCode(this.#inbox.code);
    this.#self = { id: await deviceId(code), name, device, address: formatInvite({ code, relays }) };
    if (this.#over.signal.aborted) this.#inbox.close();
  }

  /* Keeping it */

  async keep({ code = createCode({ staysOpen: true }), page }) {
    this.#page = page;
    this.#keeping = true;
    await this.#settle();
    await this.#host(code);
    this.#set('here');
    return this;
  }

  async #host(code) {
    const { name, relays } = this.#terms;
    const plain = readCode(code);
    this.code = showCode(plain);
    this.link = formatInvite({ code: plain, name, relays: relays.filter((relay) => !relay.includes('/')), circle: true }, { page: this.#page });
    const root = await placeOf(plain);
    this.#visit = new AbortController();
    const stop = () => this.#visit.abort();
    this.#over.signal.addEventListener('abort', stop, { once: true });
    await this.#place.wait(relays, root, this.#visit.signal, (line) => this.#receive(line));
  }

  /** Remove one device. The circle gets a new link, and the members who stay are told it. */
  async remove(device) {
    const id = typeof device === 'string' ? device : device.id;
    const found = [...this.#members].find(([, member]) => member?.id === id);
    if (!this.#keeping || !found) throw new PudnError('this device is not here');
    const code = createCode({ staysOpen: true });
    this.#visit.abort();
    for (const [line, member] of this.#members) {
      if (member?.id === id) line.close();
      else await line.say('again', { link: formatInvite({ code, name: this.#terms.name, relays: this.#terms.relays.filter((relay) => !relay.includes('/')), circle: true }, { page: this.#page }) }).catch(() => {});
    }
    this.#members.delete(found[0]);
    await this.#host(code);
    this.#changed();
  }

  async #receive(line) {
    const hello = await line.hear();
    if (hello.say !== 'hello') return;
    if (hello.way !== WAY) return line.say('refused', { why: MISPLACED });
    if (this.#members.size >= MAX_DEVICES - 1) return line.say('busy', { why: 'The circle is full.' });
    this.#members.set(line, null);
    const pulse = setInterval(() => void line.say('here').catch(() => {}), PULSE_MS);
    try {
      await greetCaller(line, hello, this.#terms);
      for (let said = await line.hear(); said.say === 'here'; said = await line.hear()) {
        if (said.self) await this.#admit(line, said.self);
      }
    } finally {
      clearInterval(pulse);
      this.#members.delete(line);
      this.#changed();
    }
  }

  async #admit(line, told) {
    const device = await readDevice(told, this.#terms.relays);
    const before = this.#members.get(line);
    if (!device || (before && before.id !== device.id)) throw new PudnError('the other end broke the rules');
    if (device === ELSEWHERE) {
      if (before) return;
      this.#members.set(line, ELSEWHERE);
      return this.#changed();
    }
    /* Members know the addresses of each other, so one that is here belongs to the line that told it first */
    if (!before && (device.id === this.#self.id || [...this.#members.values()].some((one) => one?.id === device.id))) throw new PudnError('this device is here already');
    if (before && before.name === device.name && before.device === device.device) return;
    this.#members.set(line, device);
    this.#changed();
  }

  /** Tell everybody at once, however many came or left in the meantime. Who cannot be reached learns only how many are here. */
  #changed() {
    this.#telling ??= setTimeout(() => {
      this.#telling = null;
      const members = [...this.#members.values()].filter(Boolean);
      const present = new Map(members.filter(({ id }) => id).map((device) => [device.id, device]));
      for (const [line, member] of this.#members) {
        if (!member) continue;
        const others = member === ELSEWHERE ? [] : [this.#self, ...present.values()].filter(({ id }) => id !== member.id);
        void line.say('circle', { devices: others.map(tellDevice), unreachable: members.length - others.length }).catch(() => {});
      }
      if (this.#over.signal.aborted) return;
      this.#show([...present.values()], members.filter((member) => member === ELSEWHERE).length);
      this.emit('change', this);
    }, ROSTER_MS);
    this.#telling.unref?.();
  }

  /* Being in it */

  async join(text) {
    const invite = parseInvite(text);
    const { relays, name } = this.#terms;
    for (const relay of invite.relays) if (!relays.includes(relay)) relays.push(relay);
    const ways = this.#place.waysTo({ peers: invite.peers, relays });
    this.code = showCode(invite.code);
    this.link = formatInvite({ ...invite, circle: true });
    await this.#settle();
    void this.#follow(invite, ways);
    return this;
  }

  async #follow(invite, ways) {
    const root = await placeOf(invite.code);
    this.#visit = new AbortController();
    const stop = () => this.#visit.abort();
    this.#over.signal.addEventListener('abort', stop, { once: true });
    void this.#place.visit(ways, root, this.#visit.signal, (line) => this.#stay(line, { name: this.#terms.name, relays: this.#terms.relays }));
  }

  async #stay(line, self) {
    const present = () => line.say('here', { self: tellDevice(this.#self) });
    let pulse;
    try {
      await greetHost(line, WAY, self);
      await present();
      pulse = setInterval(() => void present().catch(() => {}), PULSE_MS);
      for (;;) {
        const said = await line.hear();
        if (said.say === 'circle') await this.#meet(said.devices, said.unreachable);
        else if (said.say === 'again') {
          const invite = parseInvite(said.link);
          const ways = this.#place.waysTo({ peers: invite.peers, relays: invite.relays.length ? invite.relays : this.#terms.relays });
          this.code = showCode(invite.code);
          this.link = formatInvite({ ...invite, circle: true });
          this.#visit.abort();
          void this.#follow(invite, ways);
          break;
        } else if (said.say !== 'here') break;
      }
    } catch (error) {
      if (error.kind === 'refused') this.#finish();
    } finally {
      clearInterval(pulse);
      this.#set('calling');
    }
  }

  async #meet(told, missing = 0) {
    if (!Array.isArray(told) || told.length > MAX_DEVICES || !Number.isInteger(missing) || missing < 0 || missing > MAX_DEVICES) throw new PudnError('the other end broke the rules');
    const devices = await Promise.all(told.map((one) => readDevice(one, this.#terms.relays)));
    if (this.#over.signal.aborted) return;
    this.#show(devices.filter((device) => device?.id && device.id !== this.#self.id), devices.filter((device) => device === ELSEWHERE).length + missing);
    this.state = 'here';
    this.emit('change', this);
  }

  /* Sending */

  /** Send to a device that is here. The meeting this returns tells how far it is. */
  async send(device, { give = [], note = '' }) {
    const id = typeof device === 'string' ? device : device.id;
    const target = this.devices.find((one) => one.id === id);
    if (!target) throw new PudnError('this device is not here');
    if (give.length === 0 && !note) throw new PudnError('there is nothing to send');
    const meeting = await visitPlace(this.#runtime, target.address, { give, note, name: this.#terms.name, relays: this.#terms.relays });
    this.#sends.add(meeting);
    /* A circle stays for days, and what was delivered must not stay in memory with it */
    const release = ({ state }) => {
      if (state !== 'delivered' || !this.#sends.delete(meeting)) return;
      meeting.close();
    };
    const follow = (guest) => guest.on('change', release);
    meeting.guests.forEach(follow);
    meeting.on('guest', follow);
    return meeting;
  }

  #finish() {
    if (this.#over.signal.aborted) return;
    this.#over.abort();
    this.#visit.abort();
    this.#inbox?.close();
    this.state = 'closed';
    this.#show([]);
    this.emit('end', this.state);
  }

  /** Leave, or end the circle when it is ours. What is still moving stops. */
  close() {
    this.#finish();
    this.#place.close();
    for (const meeting of this.#sends) meeting.close();
  }
}

async function settled(circle, start) {
  try {
    return await start();
  } catch (error) {
    circle.close();
    throw error;
  }
}

/** Keep a circle of devices. `code` opens the one from an earlier visit again. */
export async function openCircle(runtime, { code, page, ...options } = {}) {
  const circle = new Circle(runtime, options);
  return settled(circle, () => circle.keep({ code, page }));
}

/** Join the circle of a code or link. */
export async function joinCircle(runtime, invitation, options = {}) {
  const circle = new Circle(runtime, options);
  return settled(circle, () => circle.join(invitation));
}
