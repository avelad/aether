// Measured profiles and protocol fixes for esptool-js 0.6.1.
// Keep this module independent of the browser so failure paths can be tested.
export const ROM_BAUD = 115200;
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export function transferRates(port, chip, useStub) {
  const info = port.getInfo();
  return useStub && chip === "ESP32-P4" && info.usbVendorId === 0x1a86 && info.usbProductId === 0x55d3
    ? [921600, 460800, ROM_BAUD]
    : [ROM_BAUD];
}

export function makeLoader(Loader, transport, baudrate, terminal) {
  const loader = new Loader({
    transport, baudrate, terminal: { ...terminal, clean() {} },
    serialOptions: { bufferSize: 65536 },
    resetConstructors: {
      // Upstream 0.6.1 HardReset only releases RTS; it never asserts it.
      hardReset: (t, usingUsbOtg) => ({
        async reset() {
          await t.setRTS(true);
          await sleep(usingUsbOtg ? 200 : 100);
          await t.setRTS(false);
        },
      }),
    },
  });
  // 0.6.1 has no public option for this field. The P4 ROM auto-bauds.
  // Starting at the transfer rate avoids closing/reopening WebSerial in
  // changeBaud(), which loses communication on the measured macOS bridge.
  // Pin the dependency and rerun the hardware matrix before upgrading it.
  loader.romBaudrate = baudrate;
  return loader;
}

export async function closeSession(session, reset = true) {
  try {
    if (reset) await session.loader.after("hard_reset");
  } finally {
    await session.transport.disconnect();
  }
}

export async function connectSession({ Loader, Transport, port, chip, useStub, terminal, rates = transferRates(port, chip, useStub) }) {
  let lastError;
  for (const baudrate of rates) {
    const transport = new Transport(port, false);
    const loader = makeLoader(Loader, transport, baudrate, terminal);
    const session = { loader, transport, baudrate };
    try {
      if (useStub) {
        await loader.main();
      } else {
        await loader.detectChip();
        if (loader.chip.postConnect) await loader.chip.postConnect(loader);
      }
      // The caller checks the image/chip guard before any erase or write.
      terminal.writeLine(`Transfer rate: ${baudrate} baud`);
      return session;
    } catch (error) {
      lastError = error;
      // Retrying is safe here: no flash has been erased or written yet.
      // If closing fails, do not race a second connection against that port.
      try { await loader.after("hard_reset"); } catch { /* connection failed */ }
      await transport.disconnect();
      terminal.writeLine(`Connection at ${baudrate} failed: ${error.message ?? error}`);
    }
  }
  throw lastError;
}

const word = (n) => {
  const bytes = new Uint8Array(4);
  new DataView(bytes.buffer).setUint32(0, n, true);
  return bytes;
};
const hex = (bytes) => Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");

export async function readVerified(loader, address, size, md5, onProgress = () => {}) {
  if (!loader.IS_STUB) throw new Error("Verified flash reads require a stub.");
  if (!Number.isSafeInteger(address) || address < 0 || !Number.isSafeInteger(size) || size <= 0 ||
      address + size > 0x100000000 || size > 32 * 1024 * 1024) {
    throw new Error("Invalid flash read range.");
  }
  const blockSize = 4096;
  const request = new Uint8Array(16);
  const view = new DataView(request.buffer);
  [address, size, blockSize, 64].forEach((value, i) => view.setUint32(i * 4, value, true));
  await loader.checkCommand("read flash", loader.ESP_READ_FLASH, request);
  // Allocate once: upstream readFlash() copies all previous bytes per packet,
  // and does not consume/validate the trailing digest from the stub.
  const data = new Uint8Array(size);
  let received = 0;
  while (received < size) {
    const packet = await loader.transport.read(loader.FLASH_READ_TIMEOUT);
    if (!(packet instanceof Uint8Array) || packet.length !== Math.min(blockSize, size - received)) {
      throw new Error("Unexpected flash read packet length.");
    }
    data.set(packet, received);
    received += packet.length;
    await loader.transport.write(word(received));
    onProgress(received, size);
  }
  const digest = await loader.transport.read(loader.FLASH_READ_TIMEOUT);
  if (!(digest instanceof Uint8Array) || digest.length !== 16 || hex(digest) !== md5(data)) {
    throw new Error("Flash read checksum mismatch.");
  }
  return data;
}
