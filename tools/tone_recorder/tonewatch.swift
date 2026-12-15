// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// tonewatch: record the board's 8 tones from an AVB input device on the controller host and check them as
// they stream, without storing the audio (README.md beside this file).
//
// tonewatch <device name> <seconds> <out dir> [first tone Hz] [step Hz]
//
// Each channel c carries a tone at first + c * step Hz. Each is demodulated at that frequency in blocks of
// 10 ms: the phase step from one block to the next gives the frequency; a step that differs from the
// running mean by more than 0.02 rad (a slip of a third of a sample at 1 kHz and 96 kHz) is a phase
// glitch; a block more than 1 dB from the running level is a level glitch; a block below -60 dBFS is a
// dropout. One line a second goes to seconds.txt, and every glitch to glitches.txt with its time. The
// tap's own continuity (AVAudioTime sample times) is checked too: a gap there is the recorder's, not the
// stream's. 10 s WAV files are kept at the start, the middle and the end. Every minute the device's
// nominal and actual sample rates, as the host's audio system gives them, and its samples against the
// host's clock go to rates.txt.

import AVFoundation
import CoreAudio
import Foundation

let args = CommandLine.arguments
guard args.count >= 4 else {
    print("usage: tonewatch <device name> <seconds> <out dir> [first tone Hz] [step Hz]")
    exit(2)
}
let deviceName = args[1]
let runSeconds = Double(args[2])!
let outDir = URL(fileURLWithPath: args[3])
let firstHz = args.count > 4 ? Double(args[4])! : 1000.0
let stepHz = args.count > 5 ? Double(args[5])! : 1.0
try? FileManager.default.createDirectory(at: outDir, withIntermediateDirectories: true)

func property<T>(_ id: AudioObjectID, _ selector: AudioObjectPropertySelector, _ value: inout T) -> OSStatus {
    var address = AudioObjectPropertyAddress(
        mSelector: selector, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
    var size = UInt32(MemoryLayout<T>.size)
    return AudioObjectGetPropertyData(id, &address, 0, nil, &size, &value)
}

func deviceID(named name: String) -> AudioDeviceID? {
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioHardwarePropertyDevices, mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    var size: UInt32 = 0
    AudioObjectGetPropertyDataSize(AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size)
    var ids = [AudioDeviceID](repeating: 0, count: Int(size) / MemoryLayout<AudioDeviceID>.size)
    AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size, &ids)
    for id in ids {
        var cfName: Unmanaged<CFString>?
        if property(id, kAudioObjectPropertyName, &cfName) == noErr, let n = cfName?.takeRetainedValue() as String?,
           n.hasPrefix(name)
        {
            return id
        }
    }
    return nil
}

guard let device = deviceID(named: deviceName) else {
    print("no device named \(deviceName)")
    exit(1)
}

func rates() -> (nominal: Double, actual: Double) {
    var nominal = 0.0
    var actual = 0.0
    _ = property(device, kAudioDevicePropertyNominalSampleRate, &nominal)
    _ = property(device, kAudioDevicePropertyActualSampleRate, &actual)
    return (nominal, actual)
}

let engine = AVAudioEngine()
let input = engine.inputNode
func selectDevice() -> OSStatus {
    var dev = device
    return AudioUnitSetProperty(
        input.audioUnit!, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &dev,
        UInt32(MemoryLayout<AudioDeviceID>.size))
}
let setStatus = selectDevice()
guard setStatus == noErr else {
    print("could not select the device: \(setStatus)")
    exit(1)
}
let format = input.inputFormat(forBus: 0)
let fs = format.sampleRate
let channels = Int(format.channelCount)
let block = Int(fs / 100)  // 10 ms
print("device \(deviceName) id \(device): \(channels) channels at \(fs) Hz, format \(format)")

func open(_ name: String) -> FileHandle {
    let url = outDir.appendingPathComponent(name)
    FileManager.default.createFile(atPath: url.path, contents: nil)
    return try! FileHandle(forWritingTo: url)
}
let secondsLog = open("seconds.txt")
let glitchLog = open("glitches.txt")
let rateLog = open("rates.txt")
func write(_ handle: FileHandle, _ line: String) { handle.write((line + "\n").data(using: .utf8)!) }

struct Channel {
    var hz: Double
    var rotRe = 1.0, rotIm = 0.0  // e^{-j phase} of the next sample
    var stepRe = 1.0, stepIm = 0.0
    var accRe = 0.0, accIm = 0.0
    var inBlock = 0
    var lastPhase: Double? = nil
    var meanStep: Double? = nil  // running mean of the phase step, rad per block
    var meanAmp: Double? = nil
    var secSteps = 0.0, secAmp = 0.0, secBlocks = 0
    var phaseGlitches = 0, levelGlitches = 0, dropouts = 0
    var secPhase = 0, secLevel = 0, secDrop = 0
    var sumSquares = 0.0
    var secPeak = 0.0

    init(hz: Double, fs: Double) {
        self.hz = hz
        stepRe = cos(-2 * Double.pi * hz / fs)
        stepIm = sin(-2 * Double.pi * hz / fs)
    }
}

var chans = (0..<channels).map { Channel(hz: firstHz + stepHz * Double($0), fs: fs) }
var samplesSeen: Int64 = 0
var nextSampleTime: Double? = nil
var tapGaps = 0
var firstHost: UInt64 = 0
var lastHost: UInt64 = 0
var startSample: Double = 0
var lastSample: Double = 0
var secondsDone = 0
var wav: AVAudioFile? = nil
var wavLeft = 0
let started = Date()
var timebase = mach_timebase_info_data_t()
mach_timebase_info(&timebase)

func startWav(_ name: String) {
    wav = try? AVAudioFile(forWriting: outDir.appendingPathComponent(name), settings: format.settings)
    wavLeft = Int(fs * 10)
}

func elapsed() -> Double { Double(samplesSeen) / fs }

func closeBlock(_ c: inout Channel, at t: Double) {
    let n = Double(c.inBlock)
    let re = c.accRe / n, im = c.accIm / n
    let amp = 2 * (re * re + im * im).squareRoot()
    let phase = atan2(im, re)
    c.accRe = 0; c.accIm = 0; c.inBlock = 0
    let db = 20 * log10(max(amp, 1e-12))
    if db < -60 {
        c.dropouts += 1; c.secDrop += 1
        write(glitchLog, String(format: "%.3f ch %.0f dropout %.1f dBFS", t, c.hz - firstHz, db))
        c.lastPhase = nil
        return
    }
    if let mean = c.meanAmp, abs(20 * log10(amp / mean)) > 1 {
        c.levelGlitches += 1; c.secLevel += 1
        write(glitchLog, String(format: "%.3f ch %.0f level %.2f dB from %.2f", t, c.hz - firstHz, 20 * log10(amp / mean), 20 * log10(mean)))
    }
    c.meanAmp = c.meanAmp.map { $0 * 0.99 + amp * 0.01 } ?? amp
    if let last = c.lastPhase {
        var d = phase - last
        d -= 2 * Double.pi * (d / (2 * Double.pi)).rounded()
        if let mean = c.meanStep, abs(d - mean) > 0.02 {
            c.phaseGlitches += 1; c.secPhase += 1
            write(glitchLog, String(format: "%.3f ch %.0f phase step %.4f rad against %.4f", t, c.hz - firstHz, d, mean))
        } else {
            c.meanStep = c.meanStep.map { $0 * 0.99 + d * 0.01 } ?? d
            c.secSteps += d
            c.secBlocks += 1
        }
    }
    c.lastPhase = phase
    c.secAmp += amp
}

func logSecond() {
    var line = String(format: "%d", secondsDone)
    for i in 0..<chans.count {
        let c = chans[i]
        let hz = c.secBlocks > 0 ? c.hz + (c.secSteps / Double(c.secBlocks)) / (2 * Double.pi * Double(block) / fs) : 0
        let level = 20 * log10(max(c.secAmp / 100, 1e-12))
        line += String(format: " | %.6f %.3f %d %d %d", hz, level, c.secPhase, c.secLevel, c.secDrop)
        chans[i].secSteps = 0; chans[i].secAmp = 0; chans[i].secBlocks = 0
        chans[i].secPhase = 0; chans[i].secLevel = 0; chans[i].secDrop = 0
    }
    write(secondsLog, line)
}

func logRates() {
    let r = rates()
    let hostSeconds = Double(lastHost - firstHost) * Double(timebase.numer) / Double(timebase.denom) / 1e9
    let byHost = hostSeconds > 0 ? (lastSample - startSample) / hostSeconds : 0
    write(rateLog, String(format: "%d nominal %.3f actual %.6f by-host-clock %.6f tap-gaps %d restarts %d", secondsDone, r.nominal, r.actual, byHost, tapGaps, recorderRestarts))
}

input.installTap(onBus: 0, bufferSize: 4096, format: format) { buffer, when in
    let frames = Int(buffer.frameLength)
    let sampleTime = Double(when.sampleTime)
    if let expected = nextSampleTime, abs(sampleTime - expected) > 0.5 {
        tapGaps += 1
        write(glitchLog, String(format: "%.3f recorder gap %.0f samples", elapsed(), sampleTime - expected))
        for i in 0..<chans.count { chans[i].lastPhase = nil }
    }
    nextSampleTime = sampleTime + Double(frames)
    if firstHost == 0 { firstHost = when.hostTime; startSample = sampleTime }
    lastHost = when.hostTime
    lastSample = sampleTime
    guard let data = buffer.floatChannelData else { return }
    for i in 0..<chans.count {
        var c = chans[i]
        let x = data[i]
        for k in 0..<frames {
            let v = Double(x[k])
            c.accRe += v * c.rotRe
            c.accIm += v * c.rotIm
            let re = c.rotRe * c.stepRe - c.rotIm * c.stepIm
            c.rotIm = c.rotRe * c.stepIm + c.rotIm * c.stepRe
            c.rotRe = re
            c.inBlock += 1
            if c.inBlock == block {
                let norm = 1 / (c.rotRe * c.rotRe + c.rotIm * c.rotIm).squareRoot()
                c.rotRe *= norm; c.rotIm *= norm
                closeBlock(&c, at: elapsed() + Double(k) / fs)
            }
        }
        chans[i] = c
    }
    samplesSeen += Int64(frames)
    if wavLeft > 0, let file = wav {
        try? file.write(from: buffer)
        wavLeft -= frames
        if wavLeft <= 0 { wav = nil }
    }
    while Double(samplesSeen) / fs >= Double(secondsDone + 1) {
        secondsDone += 1
        logSecond()
        if secondsDone % 60 == 0 { logRates() }
        if secondsDone == Int(runSeconds / 2) { startWav("middle.wav") }
        if secondsDone == Int(runSeconds) - 10 { startWav("end.wav") }
    }
}

// A change of the host's default devices makes the engine follow them and stop: the AVB device is chosen
// again and the engine started again, and the restart is logged (the recorder's, not the stream's).
var recorderRestarts = 0
NotificationCenter.default.addObserver(forName: .AVAudioEngineConfigurationChange, object: engine, queue: nil) { _ in
    recorderRestarts += 1
    let status = selectDevice()
    nextSampleTime = nil
    for i in 0..<chans.count { chans[i].lastPhase = nil }
    let started = (try? engine.start()) != nil
    write(glitchLog, String(format: "%.3f recorder restart %d after a configuration change: select %d, started %d", elapsed(), recorderRestarts, status, started ? 1 : 0))
}

startWav("start.wav")
do {
    try engine.start()
} catch {
    print("could not start: \(error)")
    exit(1)
}
print("recording \(runSeconds) s into \(outDir.path)")
while elapsed() < runSeconds {
    RunLoop.current.run(until: Date().addingTimeInterval(1))
    if Date().timeIntervalSince(started) > runSeconds + 120 { break }
}
engine.stop()
logRates()
var totals = "totals:"
for c in chans {
    totals += String(format: " ch%.0f phase %d level %d dropouts %d;", c.hz - firstHz, c.phaseGlitches, c.levelGlitches, c.dropouts)
}
write(rateLog, totals + String(format: " tap gaps %d, recorder restarts %d, seconds %d", tapGaps, recorderRestarts, secondsDone))
print(totals)
