// Independent macOS Vision decoder for synthetic QR render tests only.
import Foundation
import Vision
import ImageIO
let url=URL(fileURLWithPath:CommandLine.arguments[1])
let request=VNDetectBarcodesRequest()
request.symbologies=[.qr]
try VNImageRequestHandler(url:url).perform([request])
let values=(request.results ?? []).compactMap{$0.payloadStringValue}
let data=try JSONSerialization.data(withJSONObject:values)
print(String(data:data,encoding:.utf8)!)
