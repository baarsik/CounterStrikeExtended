// turn <in.mp4>: decodes the clip and prints, for every frame, how far the picture moved sideways and up or down since
// the frame before (pixels, by matching the middle of the picture), its mean brightness, the difference of the middle
// without and with that movement, and how many points of the whole picture changed.
import AVFoundation
import Foundation

let columns = 640, rows = 360
let reach = 60
let asset = AVURLAsset(url: URL(fileURLWithPath: CommandLine.arguments[1]))
let done = DispatchSemaphore(value: 0)
var found: AVAssetTrack?
Task { found = try? await asset.loadTracks(withMediaType: .video).first; done.signal() }
done.wait()
guard let track = found, let reader = try? AVAssetReader(asset: asset) else { exit(1) }
let output = AVAssetReaderTrackOutput(track: track, outputSettings: [
    kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange])
reader.add(output)
reader.startReading()

// The picture at half size; the matched part leaves out the weapon at the bottom and the crosshair in the middle.
let left = 230, right = 410, top = 60, bottom = 200
var old = [Int32](), now = [Int32](repeating: 0, count: columns * rows)

func cost(_ dx: Int, _ dy: Int, _ step: Int) -> Int {
    var sum = 0, n = 0
    var y = top
    while y < bottom {
        var x = left
        while x < right {
            let ox = x + dx, oy = y + dy
            if ox >= 0 && ox < columns && oy >= 0 && oy < rows && !(abs(x - 320) < 10 && abs(y - 180) < 10) {
                sum += Int(min(abs(now[y * columns + x] - old[oy * columns + ox]), 60)); n += 1
            }
            x += step
        }
        y += step
    }
    return n == 0 ? Int.max : sum * 1000 / n
}

var frame = 0
while let sample = output.copyNextSampleBuffer() {
    guard let buffer = CMSampleBufferGetImageBuffer(sample) else { continue }
    CVPixelBufferLockBaseAddress(buffer, .readOnly)
    let base = CVPixelBufferGetBaseAddressOfPlane(buffer, 0)!.assumingMemoryBound(to: UInt8.self)
    let stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 0)
    var light = 0
    for y in 0..<rows {
        for x in 0..<columns {
            let p = base + 2 * y * stride + 2 * x
            let v = (Int32(p[0]) + Int32(p[1]) + Int32(p[stride]) + Int32(p[stride + 1])) / 4
            now[y * columns + x] = v
            light += Int(v)
        }
    }
    CVPixelBufferUnlockBaseAddress(buffer, .readOnly)
    var bx = 0, by = 0, best = 0, still = 0
    if frame > 0 {
        still = cost(0, 0, 2)
        best = still
        for dy in stride2(-12, 12, 3) { for dx in stride2(-reach, reach, 3) {
            let c = cost(dx, dy, 5)
            if c < best || (dx == 0 && dy == 0) { if c < best { best = c; bx = dx; by = dy } }
        } }
        best = cost(bx, by, 2)
        for _ in 0..<3 {
            let cx = bx, cy = by
            for dy in (cy - 2)...(cy + 2) { for dx in (cx - 2)...(cx + 2) {
                let c = cost(dx, dy, 2)
                if c < best { best = c; bx = dx; by = dy }
            } }
            if bx == cx && by == cy { break }
        }
    }
    var changed = 0
    if frame > 0 { for i in 0..<(columns * rows) where abs(now[i] - old[i]) > 1 { changed += 1 } }
    print(frame, bx, by, light / (columns * rows), still, best, changed)
    swap(&old, &now)
    if now.isEmpty { now = [Int32](repeating: 0, count: columns * rows) }
    frame += 1
}
func stride2(_ a: Int, _ b: Int, _ s: Int) -> StrideThrough<Int> { Swift.stride(from: a, through: b, by: s) }
