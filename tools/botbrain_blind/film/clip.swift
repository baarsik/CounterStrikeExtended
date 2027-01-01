// clip encode <pictures> <out.mp4> <width> <height> <frames>   raw RGB, rows from the bottom up, 60 a second
// clip grab <in.mp4> <out.png> <frame>...                      %d in the name is the frame
// clip sheet <in.mp4> <out.png> <columns> <frame>...            these frames side by side at half size
// clip info <in.mp4>                                           frames, size and the greatest step between them
import AVFoundation
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

let framesPerSecond: Int32 = 60
let bitsPerSecond = 14_000_000
// The crosshair: arms of two pixels' width around the exact middle, the same in every clip.
let armLength = 9
let armGap = 5
let crosshair: (UInt8, UInt8, UInt8) = (60, 255, 60)

func fail(_ text: String) -> Never {
    FileHandle.standardError.write((text + "\n").data(using: .utf8)!)
    exit(1)
}

func readFully(_ file: UnsafeMutablePointer<FILE>, _ buffer: UnsafeMutablePointer<UInt8>, _ count: Int) -> Bool {
    var have = 0
    while have < count {
        let got = fread(buffer + have, 1, count - have, file)
        if got == 0 { return false }
        have += got
    }
    return true
}

func drawCrosshair(_ base: UnsafeMutablePointer<UInt8>, _ stride: Int, _ width: Int, _ height: Int) {
    func dot(_ x: Int, _ y: Int) {
        let p = base + y * stride + x * 4
        p[0] = crosshair.2; p[1] = crosshair.1; p[2] = crosshair.0; p[3] = 255
    }
    let cx = width / 2, cy = height / 2
    for d in armGap..<(armGap + armLength) {
        for w in -1...0 {
            dot(cx + d, cy + w); dot(cx - 1 - d, cy + w)
            dot(cx + w, cy + d); dot(cx + w, cy - 1 - d)
        }
    }
}

// The dates in the headers would tell the order in which the clips were made.
func eraseDates(_ path: String) {
    guard var data = FileManager.default.contents(atPath: path) else { fail("cannot read \(path)") }
    func u32(_ at: Int) -> Int { (0..<4).reduce(0) { $0 << 8 | Int(data[at + $1]) } }
    func walk(_ from: Int, _ to: Int) {
        var at = from
        while at + 8 <= to {
            var size = u32(at)
            var header = 8
            let kind = String(bytes: data[(at + 4)..<(at + 8)], encoding: .isoLatin1)!
            if size == 1 { size = u32(at + 8) << 32 | u32(at + 12); header = 16 }
            if size == 0 { size = to - at }
            if size < header || at + size > to { return }
            if ["moov", "trak", "mdia"].contains(kind) { walk(at + header, at + size) }
            if ["mvhd", "tkhd", "mdhd"].contains(kind) {
                let bytes = data[at + header] == 1 ? 16 : 8
                for i in 0..<bytes { data[at + header + 4 + i] = 0 }
            }
            at += size
        }
    }
    walk(0, data.count)
    do { try data.write(to: URL(fileURLWithPath: path)) } catch { fail("cannot write \(path)") }
}

func encode(_ input: String, _ output: String, _ width: Int, _ height: Int, _ frames: Int) {
    guard let file = fopen(input, "rb") else { fail("cannot open \(input)") }
    let url = URL(fileURLWithPath: output)
    try? FileManager.default.removeItem(at: url)
    guard let writer = try? AVAssetWriter(outputURL: url, fileType: .mp4) else { fail("cannot make \(output)") }
    writer.shouldOptimizeForNetworkUse = true
    let track = AVAssetWriterInput(mediaType: .video, outputSettings: [
        AVVideoCodecKey: AVVideoCodecType.h264, AVVideoWidthKey: width, AVVideoHeightKey: height,
        AVVideoColorPropertiesKey: [AVVideoColorPrimariesKey: AVVideoColorPrimaries_ITU_R_709_2,
            AVVideoTransferFunctionKey: AVVideoTransferFunction_ITU_R_709_2,
            AVVideoYCbCrMatrixKey: AVVideoYCbCrMatrix_ITU_R_709_2],
        AVVideoCompressionPropertiesKey: [AVVideoAverageBitRateKey: bitsPerSecond,
            AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
            AVVideoMaxKeyFrameIntervalKey: Int(framesPerSecond), AVVideoAllowFrameReorderingKey: false,
            AVVideoExpectedSourceFrameRateKey: Int(framesPerSecond)]])
    track.expectsMediaDataInRealTime = false
    let adaptor = AVAssetWriterInputPixelBufferAdaptor(assetWriterInput: track, sourcePixelBufferAttributes: [
        kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
        kCVPixelBufferWidthKey as String: width, kCVPixelBufferHeightKey as String: height])
    writer.add(track)
    guard writer.startWriting() else { fail("cannot start: \(String(describing: writer.error))") }
    writer.startSession(atSourceTime: .zero)
    let bytes = width * height * 3
    let rgb = UnsafeMutablePointer<UInt8>.allocate(capacity: bytes)
    for frame in 0..<frames {
        guard readFully(file, rgb, bytes) else { fail("only \(frame) of \(frames) frames came") }
        while !track.isReadyForMoreMediaData {
            if writer.status == .failed { fail("encoder: \(String(describing: writer.error))") }
            usleep(500)
        }
        var made: CVPixelBuffer?
        CVPixelBufferPoolCreatePixelBuffer(nil, adaptor.pixelBufferPool!, &made)
        guard let buffer = made else { fail("no picture buffer") }
        CVPixelBufferLockBaseAddress(buffer, [])
        let base = CVPixelBufferGetBaseAddress(buffer)!.assumingMemoryBound(to: UInt8.self)
        let stride = CVPixelBufferGetBytesPerRow(buffer)
        for y in 0..<height {
            var from = rgb + (height - 1 - y) * width * 3
            var to = base + y * stride
            for _ in 0..<width {
                to[0] = from[2]; to[1] = from[1]; to[2] = from[0]; to[3] = 255
                from += 3; to += 4
            }
        }
        drawCrosshair(base, stride, width, height)
        CVPixelBufferUnlockBaseAddress(buffer, [])
        guard adaptor.append(buffer, withPresentationTime: CMTime(value: Int64(frame), timescale: framesPerSecond))
        else { fail("encoder: \(String(describing: writer.error))") }
    }
    var extra: UInt8 = 0
    if fread(&extra, 1, 1, file) != 0 { fail("more than \(frames) frames came") }
    track.markAsFinished()
    writer.endSession(atSourceTime: CMTime(value: Int64(frames), timescale: framesPerSecond))
    let done = DispatchSemaphore(value: 0)
    writer.finishWriting { done.signal() }
    done.wait()
    guard writer.status == .completed else { fail("encoder: \(String(describing: writer.error))") }
    eraseDates(output)
    print("frames \(frames)")
}

func decode(_ input: String, _ each: (Int, CMTime, CVPixelBuffer) -> Void) {
    let asset = AVURLAsset(url: URL(fileURLWithPath: input))
    let done = DispatchSemaphore(value: 0)
    var found: AVAssetTrack?
    Task { found = try? await asset.loadTracks(withMediaType: .video).first; done.signal() }
    done.wait()
    guard let track = found, let reader = try? AVAssetReader(asset: asset) else { fail("cannot read \(input)") }
    let output = AVAssetReaderTrackOutput(track: track, outputSettings: [
        kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA])
    reader.add(output)
    reader.startReading()
    var frame = 0
    while let sample = output.copyNextSampleBuffer() {
        if let buffer = CMSampleBufferGetImageBuffer(sample) {
            each(frame, CMSampleBufferGetPresentationTimeStamp(sample), buffer)
            frame += 1
        }
    }
    if reader.status == .failed { fail("cannot decode \(input)") }
}

func grab(_ input: String, _ name: String, _ wanted: Set<Int>) {
    decode(input) { frame, _, buffer in
        guard wanted.contains(frame) else { return }
        CVPixelBufferLockBaseAddress(buffer, .readOnly)
        let context = CGContext(data: CVPixelBufferGetBaseAddress(buffer), width: CVPixelBufferGetWidth(buffer),
            height: CVPixelBufferGetHeight(buffer), bitsPerComponent: 8,
            bytesPerRow: CVPixelBufferGetBytesPerRow(buffer), space: CGColorSpaceCreateDeviceRGB(),
            bitmapInfo: CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue)!
        let path = name.replacingOccurrences(of: "%d", with: String(format: "%04d", frame))
        let target = CGImageDestinationCreateWithURL(URL(fileURLWithPath: path) as CFURL,
            UTType.png.identifier as CFString, 1, nil)!
        CGImageDestinationAddImage(target, context.makeImage()!, nil)
        CGImageDestinationFinalize(target)
        CVPixelBufferUnlockBaseAddress(buffer, .readOnly)
    }
}

func sheet(_ input: String, _ path: String, _ columns: Int, _ wanted: [Int]) {
    let w = 640, h = 360
    let rows = (wanted.count + columns - 1) / columns
    let page = CGContext(data: nil, width: w * columns, height: h * rows, bitsPerComponent: 8, bytesPerRow: 0,
        space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    decode(input) { frame, _, buffer in
        guard let place = wanted.firstIndex(of: frame) else { return }
        CVPixelBufferLockBaseAddress(buffer, .readOnly)
        let context = CGContext(data: CVPixelBufferGetBaseAddress(buffer), width: CVPixelBufferGetWidth(buffer),
            height: CVPixelBufferGetHeight(buffer), bitsPerComponent: 8,
            bytesPerRow: CVPixelBufferGetBytesPerRow(buffer), space: CGColorSpaceCreateDeviceRGB(),
            bitmapInfo: CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue)!
        page.draw(context.makeImage()!, in: CGRect(x: place % columns * w, y: (rows - 1 - place / columns) * h,
            width: w, height: h))
        CVPixelBufferUnlockBaseAddress(buffer, .readOnly)
    }
    let target = CGImageDestinationCreateWithURL(URL(fileURLWithPath: path) as CFURL,
        UTType.png.identifier as CFString, 1, nil)!
    CGImageDestinationAddImage(target, page.makeImage()!, nil)
    CGImageDestinationFinalize(target)
}

let a = CommandLine.arguments
if a.count == 7, a[1] == "encode", let w = Int(a[4]), let h = Int(a[5]), let n = Int(a[6]) {
    encode(a[2], a[3], w, h, n)
} else if a.count >= 5, a[1] == "grab" {
    grab(a[2], a[3], Set(a[4...].compactMap { Int($0) }))
} else if a.count >= 6, a[1] == "sheet", let columns = Int(a[4]) {
    sheet(a[2], a[3], columns, a[5...].compactMap { Int($0) })
} else if a.count == 3, a[1] == "info" {
    var count = 0, width = 0, height = 0
    var last = CMTime.invalid
    var most = 0.0
    decode(a[2]) { _, time, buffer in
        count += 1
        width = CVPixelBufferGetWidth(buffer); height = CVPixelBufferGetHeight(buffer)
        if last.isValid { most = max(most, (time - last).seconds) }
        last = time
    }
    print("frames \(count) size \(width)x\(height) longest step \(most)")
} else {
    fail("see the first lines of clip.swift")
}
