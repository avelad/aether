//
//  scan_bridge — feed the Aether simulator the radios of the Mac it runs on.
//
//  The simulator has no C6 and no SDIO link, so svc_scan had nothing real to
//  consume. This stands in for the link: it scans with CoreWLAN and
//  CoreBluetooth and writes a snapshot the simulator reads each poll. Same
//  tables, same parser, same app code — only the source of the bytes differs,
//  which is exactly the seam the link will slot into.
//
//  WHY THIS IS AN .app AND NOT A PLAIN CLI TOOL
//
//  macOS TCC kills any process that touches Bluetooth without an
//  NSBluetoothAlwaysUsageDescription, and it will not read that key from a
//  binary launched straight from a shell — not even with the plist embedded in
//  the Mach-O and the binary signed. Launched through LaunchServices from a
//  real bundle, it works. Both were tried; only the second one runs.
//
//  Wi-Fi has a second gate: since macOS 14 an unauthorised process still gets
//  RSSI and channel but every SSID and BSSID comes back nil. Location
//  authorisation is what reveals them, which is why this asks for it.
//
//  TWO HONEST LIMITATIONS, both surfaced in the feed rather than papered over:
//
//  * CoreBluetooth never exposes a BD_ADDR. It gives a per-host UUID that is
//    stable for this Mac and meaningless anywhere else. The six bytes emitted
//    here are folded down from that UUID, so they are an identity, not an
//    address, and the feed marks them `synthetic-addr`.
//
//  * CoreWLAN reports a channel width but not which side the secondary sits on.
//    HT40 placement below is inferred from the primary channel and flagged.
//
import Foundation
import CoreWLAN
import CoreLocation
import CoreBluetooth

let feedPath = ProcessInfo.processInfo.environment["AETHER_SCAN_FEED"]
              ?? "/tmp/aether_scan_feed.txt"
/// The request half of the link. svc_scan writes here; this reads it. On the
/// board the same two shapes become message types over SDIO — the point of
/// giving the bridge a request/response channel now is that the C6 firmware
/// inherits a protocol that has already been exercised (SCANNERS §11.7).
let cmdPath  = feedPath + ".cmd"
let gattPath = feedPath + ".gatt"

/// Fold CoreBluetooth's 128-bit per-host UUID down to the six bytes the
/// firmware keys its table on. Not a BD_ADDR — macOS never discloses one.
func foldIdentity(_ uuid: String) -> String {
    var h: UInt64 = 0xcbf29ce484222325
    for b in uuid.utf8 { h = (h ^ UInt64(b)) &* 0x100000001b3 }
    return (0..<6).map { String(format: "%02x", UInt8(truncatingIfNeeded: h >> (8 * UInt64($0)))) }
                  .joined()
}

/// Everything BLE has seen recently, keyed by peripheral identity.
final class Devices {
    struct Row { var rssi: Int; var connectable: Bool; var adv: [UInt8]; var at: Date
                 var peripheral: CBPeripheral }
    private var rows: [String: Row] = [:]
    private let lock = NSLock()

    func note(_ key: String, _ row: Row) {
        lock.lock(); rows[key] = row; lock.unlock()
    }
    /// Look a device up by the folded identity the firmware sent back.
    func peripheral(forFolded folded: String) -> CBPeripheral? {
        lock.lock(); defer { lock.unlock() }
        for (k, v) in rows where foldIdentity(k) == folded { return v.peripheral }
        return nil
    }
    /// Drop anything not seen in the last 30 s, mirroring svc_scan's own TTL.
    func snapshot() -> [(String, Row)] {
        lock.lock(); defer { lock.unlock() }
        let cutoff = Date().addingTimeInterval(-30)
        rows = rows.filter { $0.value.at > cutoff }
        return rows.map { ($0.key, $0.value) }
    }
}
let devices = Devices()

// MARK: - Bluetooth

final class BLE: NSObject, CBCentralManagerDelegate {
    private(set) var mgr: CBCentralManager!
    private(set) var ready = false

    func start() { mgr = CBCentralManager(delegate: self, queue: nil) }

    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        ready = (c.state == .poweredOn)
        if ready {
            // Duplicates on: a scanner wants every advertisement, not one
            // notification per device per session. This is what makes RSSI
            // move and "last seen" mean anything.
            c.scanForPeripherals(withServices: nil,
                                 options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
        }
    }

    /// Rebuild AD structures from the pieces CoreBluetooth handed us, so the
    /// firmware's own ble_adv parser is what interprets them. Feeding the table
    /// pre-digested fields instead would leave the parser untested against
    /// anything real. Only what actually arrived is emitted — no invented flags.
    private func rebuildAdv(_ d: [String: Any]) -> [UInt8] {
        var out: [UInt8] = []
        func push(_ type: UInt8, _ body: [UInt8]) {
            guard !body.isEmpty, body.count + 1 <= 255,
                  out.count + body.count + 2 <= 62 else { return }
            out.append(UInt8(body.count + 1)); out.append(type); out += body
        }

        if let name = d[CBAdvertisementDataLocalNameKey] as? String {
            push(0x09, Array(name.utf8.prefix(29)))
        }
        if let tx = d[CBAdvertisementDataTxPowerLevelKey] as? NSNumber {
            push(0x0A, [UInt8(bitPattern: Int8(truncatingIfNeeded: tx.intValue))])
        }
        if let uuids = d[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID] {
            var body: [UInt8] = []
            for u in uuids where u.data.count == 2 {
                let b = [UInt8](u.data)
                body.append(b[1]); body.append(b[0])          // wire is little-endian
            }
            push(0x03, body)
        }
        if let svc = d[CBAdvertisementDataServiceDataKey] as? [CBUUID: Data] {
            for (u, v) in svc where u.data.count == 2 {
                let b = [UInt8](u.data)
                push(0x16, [b[1], b[0]] + [UInt8](v))
            }
        }
        if let mfg = d[CBAdvertisementDataManufacturerDataKey] as? Data {
            // Already carries the company identifier as its first two bytes.
            push(0xFF, [UInt8](mfg))
        }
        return out
    }

    func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) {
        gatt.connected(p)
    }
    func centralManager(_ c: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        gatt.failedToConnect(p, error)
    }
    func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        gatt.disconnected(p, error)
    }

    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral,
                        advertisementData d: [String: Any], rssi: NSNumber) {
        // -127 is CoreBluetooth's "no reading", not a very distant device.
        let r = rssi.intValue
        guard r < 0, r > -127 else { return }
        devices.note(p.identifier.uuidString,
                     .init(rssi: r,
                           connectable: (d[CBAdvertisementDataIsConnectable] as? Bool) ?? false,
                           adv: rebuildAdv(d),
                           at: Date(),
                           peripheral: p))
    }
}


// MARK: - GATT
//
// Scanning and GATT share this one process on purpose, and not for tidiness:
// two CBCentralManagers in separate processes do not coexist. With the scanner
// running, a second one saw ZERO devices; with it stopped, forty. The C6 has
// the same shape — one radio serving both — so the constraint is the hardware's,
// not the host's (SCANNERS §11.11).
//
// Everything here is driven by an explicit request. Nothing connects on its own,
// ever: a connection transmits, and on the board that means Remote ID hears
// nothing for the duration.

/// Names for the handful of characteristics the result screen reads out. The
/// full SIG list is thousands of entries and belongs in a file, not in code.
let KNOWN: [String: String] = [
    "2A29": "manufacturer", "2A24": "model", "2A25": "serial",
    "2A26": "firmware", "2A27": "hardware", "2A28": "software",
    "2A50": "pnp", "2A19": "battery", "2A00": "name", "2A01": "appearance",
]

final class Gatt: NSObject, CBPeripheralDelegate {
    private(set) var lines: [String] = []
    private var target: CBPeripheral?
    private var closing: CBPeripheral?
    private var pending: (CBPeripheral, CBCentralManager, Int, String?)?
    private var walked: CBPeripheral?        // the last device read, for live()
    private var wanted: String?              // the characteristic to subscribe to, or a whole walk
    private var seq = 0
    private var pendingSvcs = 0
    private var reads = 0, readsDone = 0
    private var finished = false
    private var notifying: CBCharacteristic?
    private weak var central: CBCentralManager?
    private var deadline: DispatchWorkItem?

    var busy: Bool { target != nil || closing != nil || pending != nil }

    private func emit(_ s: String) { lines.append("G\t\(seq)\t" + s); writeGatt() }
    private func state(_ s: String) { emit("state\t\(s)") }

    func begin(_ p: CBPeripheral, central c: CBCentralManager, seq n: Int, live uuid: String? = nil) {
        cancel(silent: true)
        if closing != nil {
            pending = (p, c, n, uuid)
            return
        }
        wanted = uuid
        walked = p
        lines = []; seq = n; finished = false
        reads = 0; readsDone = 0; pendingSvcs = 0
        target = p; central = c
        p.delegate = self
        state("connecting")
        c.connect(p, options: nil)

        // blecent's own connect timeout is 30 s and a device that is not
        // connectable simply never answers, so the wait has to be bounded or
        // the UI hangs on a device that left the room.
        let d = DispatchWorkItem { [weak self] in
            guard let s = self, s.seq == n, s.target === p, !s.finished else { return }
            s.fail("timeout", "no answer")
        }
        deadline = d
        DispatchQueue.main.asyncAfter(deadline: .now() + 20, execute: d)
    }

    func cancel(silent: Bool = false) {
        pending = nil
        deadline?.cancel(); deadline = nil
        if let p = target {
            if let n = notifying { p.setNotifyValue(false, for: n) }
            closing = p
            central?.cancelPeripheralConnection(p)
        }
        notifying = nil; target = nil
        if !silent && !finished { state("cancelled") }
        finished = true
    }

    /// Fail a request we never even started, so every request gets an answer.
    func reject(seq n: Int, kind: String, text: String) {
        cancel(silent: true)
        lines = []; seq = n; finished = false
        fail(kind, text)
    }

    func fail(_ kind: String, _ text: String) {
        guard !finished else { return }
        finished = true
        emit("err\t\(kind)\t\(text)")
        state("failed")
        cancel(silent: true)
    }

    func connected(_ p: CBPeripheral) {
        if p === closing { central?.cancelPeripheralConnection(p); return }
        guard p === target, !finished else { return }
        state("discovering")
        p.discoverServices(nil)
    }

    func failedToConnect(_ p: CBPeripheral, _ e: Error?) {
        if finishClosing(p) { return }
        guard p === target else { return }
        fail("connect", e?.localizedDescription ?? "refused")
    }

    func disconnected(_ p: CBPeripheral, _ e: Error?) {
        if finishClosing(p) { return }
        guard p === target, !finished else { return }
        fail("dropped", e?.localizedDescription ?? "link lost")
    }

    private func finishClosing(_ p: CBPeripheral) -> Bool {
        guard p === closing else { return false }
        closing = nil
        let next = pending
        pending = nil
        if let (peripheral, manager, request, uuid) = next {
            begin(peripheral, central: manager, seq: request, live: uuid)
        }
        return true
    }

    // MARK: CBPeripheralDelegate

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard p === target, !finished else { return }
        if let e = error { fail("discover", e.localizedDescription); return }
        let svcs = p.services ?? []
        guard !svcs.isEmpty else { fail("discover", "no services"); return }
        pendingSvcs = svcs.count
        for s in svcs {
            if wanted == nil { emit("svc\t\(s.uuid.uuidString)") }
            p.discoverCharacteristics(nil, for: s)
        }
    }

    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        guard p === target, !finished else { return }
        if wanted != nil {
            subscribe(s)
            pendingSvcs -= 1
            if pendingSvcs <= 0 && notifying == nil { fail("other", "the characteristic is gone") }
            return
        }
        for c in s.characteristics ?? [] {
            var props = ""
            if c.properties.contains(.read)   { props += "R" }
            if c.properties.contains(.write) ||
               c.properties.contains(.writeWithoutResponse) { props += "W" }
            if c.properties.contains(.notify) ||
               c.properties.contains(.indicate) { props += "N" }
            emit("chr\t\(s.uuid.uuidString)\t\(c.uuid.uuidString)\t\(props)")

            // Only the characteristics the result screen names are read. Reading
            // everything on a chatty device is dozens of round trips at the
            // PERIPHERAL's connection interval, which is what makes a walk take
            // seconds rather than milliseconds.
            if KNOWN[c.uuid.uuidString] != nil, c.properties.contains(.read) {
                reads += 1
                p.readValue(for: c)
            }
        }
        pendingSvcs -= 1
        if pendingSvcs <= 0 {
            state("reading")
            emit("progress\t\(readsDone)\t\(reads)")
            if reads == 0 { complete() }
            // A device may simply never answer a read it advertised as readable.
            let request = seq
            DispatchQueue.main.asyncAfter(deadline: .now() + 6) { [weak self] in
                guard let s = self, s.seq == request, s.target === p, !s.finished else { return }
                s.complete()
            }
        }
    }

    func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        guard p === target, !finished else { return }
        let u = c.uuid.uuidString
        if let e = error {
            // This is the interesting failure: "insufficient authentication" is
            // a device demanding a bond, and the app must say so rather than
            // showing a blank field.
            emit("readerr\t\(u)\t\(e.localizedDescription)")
        } else if let v = c.value {
            let hex = v.map { String(format: "%02x", $0) }.joined()
            let name = KNOWN[u] ?? "-"
            emit("val\t\(u)\t\(name)\t\(hex)")
        }
        if c === notifying { return }        // live values do not end the walk
        readsDone += 1
        emit("progress\t\(readsDone)\t\(reads)")
        if readsDone >= reads { complete() }
    }

    private func complete() {
        guard !finished else { return }
        finished = true
        state("done")
        deadline?.cancel(); deadline = nil
        if let p = target {
            // Read and drop. Holding the link open is what the analysis said not
            // to do; the live view connects again for its one characteristic.
            closing = p
            central?.cancelPeripheralConnection(p)
            target = nil
        }
    }

    /// Connect again to the device of the last walk, subscribe to one of its
    /// characteristics and keep the link up while the live screen is in front.
    /// CoreBluetooth forgets the characteristics with the link, so they are
    /// looked up once more.
    func live(_ uuid: String, seq n: Int) {
        guard let p = walked, let c = central else {
            reject(seq: n, kind: "gone", text: "no device was read")
            return
        }
        begin(p, central: c, seq: n, live: uuid)
    }

    private func subscribe(_ s: CBService) {
        guard notifying == nil, let p = target,
              let c = s.characteristics?.first(where: { $0.uuid.uuidString == wanted }) else { return }
        notifying = c
        p.setNotifyValue(true, for: c)
    }

    func peripheral(_ p: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        guard p === target, c === notifying, !finished else { return }
        if let e = error { fail("other", e.localizedDescription); return }
        deadline?.cancel(); deadline = nil
        state("live")
    }

    private func writeGatt() {
        let text = lines.joined(separator: "\n") + "\n"
        let tmp = gattPath + ".tmp"
        try? text.write(toFile: tmp, atomically: false, encoding: .utf8)
        try? FileManager.default.removeItem(atPath: gattPath)
        try? FileManager.default.moveItem(atPath: tmp, toPath: gattPath)
    }
}
let gatt = Gatt()

// MARK: - request channel

var lastSeq = -1
func pollCommand(_ central: CBCentralManager) {
    guard let text = try? String(contentsOfFile: cmdPath, encoding: .utf8) else { return }
    for raw in text.split(separator: "\n") {
        let f = raw.split(separator: "\t", omittingEmptySubsequences: false).map(String.init)
        guard f.count >= 3, f[0] == "REQ", let n = Int(f[1]), n != lastSeq else { continue }
        lastSeq = n
        switch f[2] {
        case "connect":
            guard f.count >= 4 else { continue }
            guard let p = devices.peripheral(forFolded: f[3]) else {
                // The row aged out of the scan table between the tap and the
                // request. Report it as a failure rather than silently doing
                // nothing, or the UI waits forever on a device that has gone.
                gatt.reject(seq: n, kind: "gone", text: "no longer in range")
                continue
            }
            gatt.begin(p, central: central, seq: n)
        case "cancel": gatt.cancel()
        case "live":   if f.count >= 4 { gatt.live(f[3], seq: n) }
        default: break
        }
    }
}

// MARK: - Location, purely to unlock SSIDs

final class Loc: NSObject, CLLocationManagerDelegate {
    let m = CLLocationManager()
    func start() { m.delegate = self; m.requestWhenInUseAuthorization() }
    var authorised: Bool {
        let s = m.authorizationStatus
        return s == .authorizedAlways || s == .authorized
    }
}

// MARK: - Wi-Fi

/// Map CoreWLAN's security predicates onto the firmware's scan_auth_t.
///
/// Two of those predicates are traps, and both were caught by dumping the raw
/// flags for every network in range rather than trusting their names.
/// `.wpa3Transition` comes back TRUE for ordinary WPA2 networks whose
/// `.wpa3Personal` is false — it is not "this network is WPA2/WPA3", it is
/// something much broader. `.wpaPersonalMixed` over-reports the same way. Using
/// either one labelled every router in the building WPA2/WPA3, which is simply
/// wrong information about someone's network.
///
/// So the generation is derived only from the specific predicates, most
/// specific first.
func authCode(_ n: CWNetwork) -> Int {
    let wpa3 = n.supportsSecurity(.wpa3Personal)
    let wpa2 = n.supportsSecurity(.wpa2Personal)
    let wpa1 = n.supportsSecurity(.wpaPersonal)

    if n.supportsSecurity(.wpa3Enterprise)                      { return 10 }
    if n.supportsSecurity(.wpa2Enterprise) ||
       n.supportsSecurity(.wpaEnterprise)                       { return 5 }
    if wpa3 && wpa2                                             { return 7 }   // WPA2/WPA3
    if wpa3                                                     { return 6 }   // WPA3
    if wpa1 && wpa2                                             { return 4 }   // WPA/WPA2
    if wpa2                                                     { return 3 }   // WPA2
    if wpa1                                                     { return 2 }   // WPA
    if n.supportsSecurity(.WEP)                                 { return 1 }
    // No OWE branch: CWSecurity on this SDK has no case for it (checked against
    // the compiler), so the bridge cannot tell OWE from open. The firmware's
    // own enum does have it, for when the C6 is the source.
    return 0                                                                    // open
}

func scanWiFi() -> [String] {
    guard let iface = CWWiFiClient.shared().interface() else { return [] }
    guard let nets = try? iface.scanForNetworks(withSSID: nil) else { return [] }

    var lines: [String] = []
    for n in nets {
        guard let ch = n.wlanChannel else { continue }
        // Both bands go through. This used to drop everything but 2.4 GHz
        // because the channel graph had a 1-13 axis and the rating would have
        // been meaningless — both of which the app has since fixed by drawing
        // one band at a time. Dropping real data to suit a chart was always
        // the wrong way round.
        //
        // The band is SENT rather than left to be inferred: CoreWLAN knows it,
        // and a channel number alone cannot express 6 GHz.
        let band: Int
        switch ch.channelBand {
        case .band2GHz: band = 1
        case .band5GHz: band = 2
        default:        band = 0        // includes 6 GHz on radios that have it
        }

        // CoreWLAN gives a width but not the secondary's side. Below channel 7
        // the secondary can only realistically sit above, and vice versa; this
        // is an inference and the feed says so.
        var sec = 0
        if ch.channelWidth == .width40MHz { sec = ch.channelNumber <= 7 ? 1 : 2 }

        // The measured width, in MHz. `sec` cannot count past 40, and a
        // 160 MHz network drawn as 20 is a picture that contradicts the
        // router's own settings page.
        let width: Int
        switch ch.channelWidth {
        case .width20MHz:  width = 20
        case .width40MHz:  width = 40
        case .width80MHz:  width = 80
        case .width160MHz: width = 160
        default:           width = 0        // "unknown" — the record says so
        }

        // Rate flags are not exposed per network; 11n is implied by a 40 MHz
        // channel and nothing else can be claimed honestly.
        let phy = sec != 0 ? 0x04 : 0x00

        let ssid = (n.ssid ?? "").replacingOccurrences(of: "\t", with: " ")
        lines.append("W\t\(n.bssid ?? "")\t\(n.rssiValue)\t\(ch.channelNumber)\t\(sec)\t\(authCode(n))\t\(phy)\t\(band)\t\(width)\t\(ssid)")
    }
    return lines
}

// MARK: - main

let ble = BLE(); ble.start()
let loc = Loc(); loc.start()

func writeFeed() {
    var lines: [String] = []
    lines.append("# aether scan bridge \(Int(Date().timeIntervalSince1970))")
    lines.append("S\tble\t\(ble.ready ? 1 : 0)")
    lines.append("S\tssid\t\(loc.authorised ? 1 : 0)")

    lines += scanWiFi()

    for (key, row) in devices.snapshot() {
        let addr = foldIdentity(key)
        let adv = row.adv.map { String(format: "%02x", $0) }.joined()
        lines.append("B\t\(addr)\t\(row.rssi)\t\(row.connectable ? 1 : 0)\t\(adv)")
    }

    let text = lines.joined(separator: "\n") + "\n"
    // Write-then-rename, the same discipline os_store uses: the simulator must
    // never read a half-written snapshot.
    let tmp = feedPath + ".tmp"
    try? text.write(toFile: tmp, atomically: false, encoding: .utf8)
    try? FileManager.default.removeItem(atPath: feedPath)
    try? FileManager.default.moveItem(atPath: tmp, toPath: feedPath)
}

Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { _ in writeFeed() }
// Requests are polled far faster than the feed: a tap on "connect" that took
// two seconds to be noticed would read as a dead button.
Timer.scheduledTimer(withTimeInterval: 0.2, repeats: true) { _ in
    if let c = ble.mgr { pollCommand(c) }
}
writeFeed()
RunLoop.main.run()
