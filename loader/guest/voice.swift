// Turns a saved description of a voice into Apple's own voice object, and back.
import Foundation
import TextToSpeech
@_cdecl("voice_object") public func voiceObject(_ d: UnsafeRawPointer, _ n: Int) -> UnsafeMutableRawPointer? {
  do { let v = try JSONDecoder().decode(CoreSynthesizer.Voice.self, from: Data(bytes: d, count: n)); return Unmanaged.passRetained(v as AnyObject).toOpaque() }
  catch { fputs("voice description: \(error)\n", stderr); return nil } }
@_cdecl("voice_json") public func voiceJSON(_ o: UnsafeRawPointer) -> UnsafeMutableRawPointer? {
  guard let v = Unmanaged<AnyObject>.fromOpaque(o).takeUnretainedValue() as Any as? CoreSynthesizer.Voice, let d = try? JSONEncoder().encode(v) else { return nil }
  return Unmanaged.passRetained(d as NSData).toOpaque() }
