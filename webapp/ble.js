// Web Bluetooth connection to the CardioRing firmware (lib/telemetry/ble_sink.cpp).

import { encodePingRequest } from './decode.js';

export const UUID = Object.freeze({
  heartRateService: 0x180d,
  heartRateMeasurement: 0x2a37,
  plxService: 0x1822,
  plxContinuous: 0x2a5f,
  cardioService: '4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60',
  beat: '4f9a0002-7c1e-4b6d-9a2f-3e8c5d1b7a60',
  status: '4f9a0003-7c1e-4b6d-9a2f-3e8c5d1b7a60',
  raw: '4f9a0004-7c1e-4b6d-9a2f-3e8c5d1b7a60',
  ping: '4f9a0005-7c1e-4b6d-9a2f-3e8c5d1b7a60',
});

export const DEVICE_NAME = 'CardioRing';

export function bluetoothAvailable() {
  return typeof navigator !== 'undefined' && 'bluetooth' in navigator;
}

// handlers: { hrm, plx, beat, status, raw, ping } each receive a DataView
// (status also gets `fromRead = true` for the one read made on connect);
// onDisconnect() fires when the link drops; onLog(message) reports progress.
export class CardioRingConnection {
  constructor(handlers, { onDisconnect = () => {}, onLog = () => {} } = {}) {
    this.handlers = handlers;
    this.onDisconnect = onDisconnect;
    this.onLog = onLog;
    this.device = null;
    this.hasRaw = false;
    this.pingChar = null;
    this.listening = new WeakSet();
    this.handleDisconnect = () => this.onDisconnect();
  }

  get connected() {
    return Boolean(this.device && this.device.gatt.connected);
  }

  // Opens the browser's device picker. Must run from a user gesture (a click).
  async requestAndConnect() {
    const device = await navigator.bluetooth.requestDevice({
      filters: [{ namePrefix: DEVICE_NAME }, { services: [UUID.heartRateService] }],
      optionalServices: [UUID.heartRateService, UUID.plxService, UUID.cardioService],
    });
    if (this.device && this.device !== device) {
      this.device.removeEventListener('gattserverdisconnected', this.handleDisconnect);
    }
    this.device = device;
    device.addEventListener('gattserverdisconnected', this.handleDisconnect);
    await this.connect();
  }

  // Reconnects to the device picked earlier, without the picker.
  async connect() {
    if (!this.device) {
      throw new Error('No device selected');
    }
    this.onLog(`Connecting to ${this.device.name || 'device'}...`);
    const server = await this.device.gatt.connect();

    const hrs = await server.getPrimaryService(UUID.heartRateService);
    const plx = await server.getPrimaryService(UUID.plxService);
    const cardio = await server.getPrimaryService(UUID.cardioService);

    await this.subscribe(await hrs.getCharacteristic(UUID.heartRateMeasurement), this.handlers.hrm);
    await this.subscribe(await plx.getCharacteristic(UUID.plxContinuous), this.handlers.plx);
    await this.subscribe(await cardio.getCharacteristic(UUID.beat), this.handlers.beat);

    const status = await cardio.getCharacteristic(UUID.status);
    await this.subscribe(status, this.handlers.status);
    // Status is only notified every 5 s; read it once so the panel fills now.
    // A read is not a notification, so it is kept out of the loss statistics.
    this.handlers.status(await status.readValue(), true);

    // The raw characteristic only exists when the firmware is built with
    // BLE_RAW_STREAM_ENABLE=1 (the default).
    this.hasRaw = false;
    try {
      const raw = await cardio.getCharacteristic(UUID.raw);
      await this.subscribe(raw, this.handlers.raw);
      this.hasRaw = true;
    } catch (err) {
      if (err.name !== 'NotFoundError') throw err;
      this.onLog('Firmware has no raw characteristic (built with BLE_RAW_STREAM_ENABLE=0)');
    }

    // Ping (latency and clock sync) needs firmware from the same version as
    // this page; older firmware simply has no ping statistics.
    this.pingChar = null;
    try {
      const ping = await cardio.getCharacteristic(UUID.ping);
      await this.subscribe(ping, this.handlers.ping);
      this.pingChar = ping;
    } catch (err) {
      if (err.name !== 'NotFoundError') throw err;
      this.onLog('Firmware has no ping characteristic: latency is unavailable');
    }
    this.onLog('Connected');
  }

  // Chrome may return the same characteristic object after a reconnect, so a
  // listener is attached only once per object.
  async subscribe(characteristic, handler) {
    if (!this.listening.has(characteristic)) {
      this.listening.add(characteristic);
      characteristic.addEventListener('characteristicvaluechanged', (event) => {
        try {
          handler(event.target.value);
        } catch (err) {
          this.onLog(`Bad packet: ${err.message}`);
        }
      });
    }
    await characteristic.startNotifications();
  }

  get hasPing() {
    return this.pingChar !== null;
  }

  // Write-without-response is the lightest request: no ATT acknowledgement
  // travels back. The round trip is this write going up plus the echo
  // notification coming down.
  async sendPing(token) {
    const bytes = encodePingRequest(token);
    if (this.pingChar.properties.writeWithoutResponse && this.pingChar.writeValueWithoutResponse) {
      await this.pingChar.writeValueWithoutResponse(bytes);
    } else {
      await this.pingChar.writeValue(bytes);
    }
  }

  disconnect() {
    if (this.connected) {
      this.device.gatt.disconnect();
    }
  }
}
