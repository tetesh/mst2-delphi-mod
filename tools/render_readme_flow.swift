// Generate the English/Russian README diagrams with native macOS frameworks.
// Usage: swift tools/render_readme_flow.swift docs/images
// The PNG is the reduced-motion fallback; both GIFs loop over 72 frames.
import AppKit
import ImageIO
import CoreGraphics
let output = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
let w = 760, h = 280, frames = 72
let bg = NSColor(srgbRed:0.051,green:0.067,blue:0.090,alpha:1)
let border = NSColor(srgbRed:0.23,green:0.29,blue:0.35,alpha:1)
let fg = NSColor(srgbRed:0.79,green:0.84,blue:0.89,alpha:1)
let cyan = NSColor(srgbRed:0.19,green:0.83,blue:0.86,alpha:1)
let violet = NSColor(srgbRed:0.71,green:0.61,blue:1.0,alpha:1)
let amber = NSColor(srgbRed:0.96,green:0.73,blue:0.39,alpha:1)
func line(_ x1:CGFloat,_ y1:CGFloat,_ x2:CGFloat,_ y2:CGFloat,_ color:NSColor,_ width:CGFloat=1.3) {
 let p=NSBezierPath();p.move(to:NSPoint(x:x1,y:y1));p.line(to:NSPoint(x:x2,y:y2));p.lineWidth=width;color.setStroke();p.stroke()
}
func label(_ text:String,_ center:CGFloat,_ y:CGFloat,_ color:NSColor=fg,_ size:CGFloat=13) {
 let a:[NSAttributedString.Key:Any]=[.font:NSFont.systemFont(ofSize:size,weight:.medium),.foregroundColor:color]
 let s=(text as NSString).size(withAttributes:a);(text as NSString).draw(at:NSPoint(x:center-s.width/2,y:y),withAttributes:a)
}
for language in ["ru","en"] {
 let gif=CGImageDestinationCreateWithURL(output.appendingPathComponent("readme-flow.\(language).gif") as CFURL,"com.compuserve.gif" as CFString,frames,nil)!
 CGImageDestinationSetProperties(gif,[kCGImagePropertyGIFDictionary:[kCGImagePropertyGIFLoopCount:0]] as CFDictionary)
 let titles=language=="ru" ? ["2-й видеопоток · карта","Подсказки по маршруту","Медиа и обложки"] : ["2nd video stream · map","Route guidance","Media & artwork"]
 let destinations=language=="ru" ? ["Карта на AID","Виджеты навигации","Медиа-виджеты"] : ["AID map","Navigation widgets","Media widgets"]
 let colors=[cyan,violet,amber];let ys:[CGFloat]=[148,98,48]
 for frame in 0..<frames {
  autoreleasepool {
   let rep=NSBitmapImageRep(bitmapDataPlanes:nil,pixelsWide:w,pixelsHigh:h,bitsPerSample:8,samplesPerPixel:4,hasAlpha:true,isPlanar:false,colorSpaceName:.deviceRGB,bytesPerRow:0,bitsPerPixel:0)!
   NSGraphicsContext.saveGraphicsState();NSGraphicsContext.current=NSGraphicsContext(bitmapImageRep:rep)
   bg.setFill();NSBezierPath(roundedRect:NSRect(x:0,y:0,width:w,height:h),xRadius:12,yRadius:12).fill()
   let phone=NSBezierPath(roundedRect:NSRect(x:98,y:218,width:25,height:42),xRadius:4,yRadius:4);phone.lineWidth=1.6;cyan.setStroke();phone.stroke();line(106,223,115,223,cyan)
   let hu=NSBezierPath(roundedRect:NSRect(x:351,y:224,width:58,height:30),xRadius:4,yRadius:4);hu.lineWidth=1.5;fg.setStroke();hu.stroke();line(359,231,401,231,border)
   let aid=NSBezierPath(roundedRect:NSRect(x:620,y:224,width:64,height:30),xRadius:12,yRadius:12);aid.lineWidth=1.5;fg.setStroke();aid.stroke()
   border.setStroke();NSBezierPath(ovalIn:NSRect(x:627,y:231,width:16,height:16)).stroke();NSBezierPath(ovalIn:NSRect(x:662,y:231,width:16,height:16)).stroke();line(646,239,659,239,cyan)
   label(language=="ru" ? "Телефон" : "Phone",110,202)
   label("Android Auto · CarPlay",110,184,fg,12)
   label("Delphi MST2",380,194);label("Active Info Display",652,194)
   for x:CGFloat in [110,380,652] {line(x,41,x,177,border.withAlphaComponent(0.7),1)}
   for lane in 0..<3 {
    let y=ys[lane],color=colors[lane]
    label(titles[lane],242,y+11,color,13);label(destinations[lane],516,y+11,color,13)
    line(118,y,369,y,color.withAlphaComponent(0.42));line(388,y,641,y,color.withAlphaComponent(0.42))
    line(363,y+3,369,y,color);line(363,y-3,369,y,color);line(635,y+3,641,y,color);line(635,y-3,641,y,color)
    for x:CGFloat in [110,380,652] {color.setFill();NSBezierPath(ovalIn:NSRect(x:x-2.5,y:y-2.5,width:5,height:5)).fill()}
    let t=(Double(frame)/Double(frames)+Double(lane)*0.27).truncatingRemainder(dividingBy:1)
    let x:Double=t<0.5 ? 122+239*(t*2) : 392+241*((t-0.5)*2)
    let fade=min(1.0,min(t*12,(1-t)*12))
    color.withAlphaComponent(0.13*fade).setFill();NSBezierPath(ovalIn:NSRect(x:x-8,y:y-8,width:16,height:16)).fill()
    color.withAlphaComponent(fade).setFill();NSBezierPath(ovalIn:NSRect(x:x-2.5,y:y-2.5,width:5,height:5)).fill()
   }
   label(language=="ru" ? "Основной экран Android Auto или CarPlay остаётся на ГУ" : "The main Android Auto or CarPlay screen stays on the head unit",380,9,fg.withAlphaComponent(0.7),11)
   NSGraphicsContext.restoreGraphicsState()
   CGImageDestinationAddImage(gif,rep.cgImage!,[kCGImagePropertyGIFDictionary:[kCGImagePropertyGIFDelayTime:0.06]] as CFDictionary)
   if frame==0 {try! rep.representation(using:.png,properties:[:])!.write(to:output.appendingPathComponent("readme-flow.\(language).png"))}
  }
 }
 if !CGImageDestinationFinalize(gif) {fatalError("GIF finalization failed")}
}
