"""Create editable, uncompressed draw.io XML and matching standalone SVG previews."""
from pathlib import Path
import xml.etree.ElementTree as ET
from html import escape

OUT = Path(__file__).resolve().parents[1] / 'report'

class Diagram:
    def __init__(self, name, title, width, height):
        self.name, self.width, self.height = name, width, height
        self.doc = ET.Element('mxfile', host='app.diagrams.net')
        page = ET.SubElement(self.doc, 'diagram', id=name, name=title)
        model = ET.SubElement(page, 'mxGraphModel', grid='1', gridSize='10', page='1', pageScale='1', pageWidth=str(width), pageHeight=str(height))
        self.root = ET.SubElement(model, 'root')
        ET.SubElement(self.root, 'mxCell', id='0')
        ET.SubElement(self.root, 'mxCell', id='1', parent='0')
        self.svg = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" role="img"><title>{escape(title)}</title>', '<defs><marker id="arrow" markerWidth="10" markerHeight="10" refX="9" refY="3" orient="auto-start-reverse"><path d="M0,0 L9,3 L0,6" fill="#35577b"/></marker></defs>', f'<rect width="{width}" height="{height}" fill="white"/>']
        self.boxes = {}
        self.box('title', title, 20, 15, width-40, 50, '#173555', '#ffffff')

    def box(self, id, label, x, y, w, h, fill='#edf4ff', color='#173555'):
        cell = ET.SubElement(self.root, 'mxCell', id=id, value=label, style=f'rounded=1;whiteSpace=wrap;html=0;fillColor={fill};fontColor={color};strokeColor=#7894b2;fontSize=16;fontFamily=Arial;', vertex='1', parent='1')
        ET.SubElement(cell, 'mxGeometry', x=str(x), y=str(y), width=str(w), height=str(h), attrib={'as':'geometry'})
        self.boxes[id] = (x,y,w,h)
        self.svg.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="8" fill="{fill}" stroke="#7894b2"/>')
        lines = label.split('\n')
        for i,line in enumerate(lines):
            self.svg.append(f'<text x="{x+w/2}" y="{y+h/2+(i-(len(lines)-1)/2)*22+5}" text-anchor="middle" font-family="Arial,sans-serif" font-size="16" fill="{color}">{escape(line)}</text>')

    def edge(self, a, b, label='', both=False):
        ax,ay,aw,ah=self.boxes[a]; bx,by,bw,bh=self.boxes[b]
        if by >= ay+ah:
            p=(ax+aw/2,ay+ah); q=(bx+bw/2,by)
        else:
            p=(ax+aw,ay+ah/2); q=(bx,by+bh/2)
        cell=ET.SubElement(self.root,'mxCell',id=f'e{len(self.root)}',value=label,edge='1',parent='1',source=a,target=b,style='edgeStyle=orthogonalEdgeStyle;rounded=0;html=0;strokeColor=#35577b;fontSize=14;labelBackgroundColor=#ffffff;endArrow=block;'+('startArrow=block;' if both else ''))
        ET.SubElement(cell,'mxGeometry',relative='1',attrib={'as':'geometry'})
        start=' marker-start="url(#arrow)"' if both else ''
        self.svg.append(f'<path d="M{p[0]} {p[1]} L{q[0]} {q[1]}" fill="none" stroke="#35577b" stroke-width="2" marker-end="url(#arrow)"{start}/>')
        if label:
            x=(p[0]+q[0])/2; y=(p[1]+q[1])/2
            self.svg.append(f'<rect x="{x-len(label)*3.8}" y="{y-17}" width="{len(label)*7.6}" height="20" fill="white"/><text x="{x}" y="{y-2}" text-anchor="middle" font-family="Arial" font-size="14" fill="#173555">{escape(label)}</text>')

    def save(self):
        ET.indent(self.doc)
        ET.ElementTree(self.doc).write(OUT/(self.name+'.xml'),encoding='utf-8',xml_declaration=True)
        (OUT/(self.name+'.svg')).write_text(''.join(self.svg)+'</svg>',encoding='utf-8')

def main():
    d=Diagram('system_block_diagram','Pico Sports | high-level system design',1200,1000)
    d.box('inputs','PLAYER INPUT\nMPU6050 acceleration + rotation\nJoystick navigation / lane position\nRed button: hold to capture',60,100,430,125)
    d.box('controller','HANDHELD PICO W\n100 Hz motion sampling and calibration\nMounting correction: (-X, -Y, +Z)\nFeature extraction / throw classification\nCapture buffer and reliable commands',60,295,430,155)
    d.edge('inputs','controller','I2C / ADC / GPIO')
    d.box('hotspot','iPHONE PERSONAL HOTSPOT\nBoth Pico Ws join as Wi-Fi clients\nRoutes local UDP packets\nNo cloud processing required',700,295,430,155)
    d.edge('controller','hotspot','UDP over Wi-Fi',True)
    d.box('ground','GROUND-STATION PICO W\nReceive input, throws and raw samples\nMenus / 1-5 players / game state\nTrajectory physics and scoring\nBowling / basketball / cup pong',700,535,430,155)
    d.edge('hotspot','ground','UDP over Wi-Fi',True)
    d.box('host','OPTIONAL USB HOST\nSerial diagnostics and commands\nLabeled samples / trajectory targets\nCSV logging and offline training',60,535,430,155,'#f5f1ff')
    d.edge('host','ground','USB serial',True)
    d.box('video','VGA DISPLAY\nPIO + DMA scanout\nMenus, trajectories and scores',650,790,250,110)
    d.box('audio','AUDIO OUTPUT\nSPI to MCP4822 VoutA\nMusic / impacts / strikes',930,790,250,110)
    d.edge('ground','video'); d.edge('ground','audio')
    d.box('note','Gameplay is local to the two Pico Ws; the computer is optional for normal play.\nThe controller sends motion results and buffered samples; the ground station runs the games.',60,925,1080,60,'#fff8df')
    d.save()

    d=Diagram('hardware_schematic','Pico Sports | high-level connection schematic',1200,1530)
    d.box('cp','HANDHELD PICO W\n3.3 V GPIO / common local GND\nUSB or confirmed board power source',30,95,420,90)
    rows=[('imu','GP8 (SDA) / GP9 (SCL)','MPU6050\nSDA / SCL; AD0 to GND\nVCC to 3V3; GND to GND'),('joy','GP26 (ADC0) / GP27 (ADC1)','JOYSTICK\nVy = horizontal / Vx = vertical\nSupply 3V3; GND to GND'),('button','GP14 (internal pull-up)','RED NORMALLY OPEN BUTTON\nGP14 -- switch -- GND\nPressed = LOW; old GP28 SW unused')]
    for i,(id,left,right) in enumerate(rows):
        y=215+i*125
        d.box(id+'pin',left,30,y,420,95)
        d.box(id,right,700,y,470,95)
        d.edge(id+'pin',id,'signal connection')
    d.box('wifi','WIRELESS LINK: handheld Pico W <--> iPhone hotspot <--> ground-station Pico W\nNo signal cable or shared ground wire is required between the two wireless boards.',30,605,1140,65,'#f5f1ff')
    d.box('gp','GROUND-STATION PICO W\n3.3 V GPIO / common local GND',30,700,420,70)
    d.box('vga','VGA CONNECTOR\nGP16 -> pin 13 (HSync)\nGP17 -> pin 14 (VSync)\nGP18 -> 470 ohms -> pin 2 (green)\nGP19 -> 330 ohms -> pin 2 (green)\nGP20 -> 330 ohms -> pin 3 (blue)\nGP21 -> 330 ohms -> pin 1 (red)\nGND -> VGA signal returns',700,700,470,215)
    d.edge('gp','vga','PIO video signals')
    d.box('spi','SPI AUDIO SIGNALS\nGP5 = CS\nGP6 = SCK\nGP7 = SDI',30,965,420,125)
    d.box('dac','MCP4822 DAC\nCS / SCK / SDI from Pico W\nVDD = 3V3; VSS = GND\nLDAC tied to GND (required fix)\nUse VoutA; VoutB unused',700,965,470,125)
    d.edge('spi','dac','SPI / 10 MHz')
    d.box('amp','LAB 1 ANALOG OUTPUT STAGE\nVoutA -> output / amplification -> speaker\n1 uF coupling / 10 kohm volume pot\nPowered speaker line input; see audio circuit.',700,1175,470,125,'#fff8df')
    d.edge('dac','amp','analog VoutA')
    d.box('power','POWER AND GROUND\nEach local circuit shares its Pico GND.\nSensor and joystick use 3.3 V.\nDAC bypass: 100 nF + 10 uF.\nDo not connect a speaker directly to the DAC.',30,1175,420,125,'#fff8df')
    d.box('note','Connection-level schematic: GP numbers are GPIO numbers, not physical header pin numbers.\nThe two green resistors meet at the same VGA pin 2 node.\nSee the team-verified audio diagram for output-stage values and power connections.',30,1370,1140,100,'#fff8df')
    d.save()

def throw_lifecycle():
    d=Diagram('throw_lifecycle','Pico Sports | from button press to game result',1100,990)
    steps=[
        ('ready','READY\nController connected and calibrated\nSelect game / player and adjust position'),
        ('press','PRESS AND HOLD RED BUTTON\nDebounce active-low GP14 input\nAuthorize capture; retain leading samples'),
        ('capture','CAPTURE MOTION\nSample IMU at 100 Hz while held\nRelease ends capture; maximum window is 3 s'),
        ('process','VALIDATE AND INTERPRET\nCheck sample count, I2C, timing and saturation\nCorrect orientation; extract motion features'),
        ('transfer','TRANSFER RESULT\nSend throw result and buffered samples over UDP\nRequest / session IDs prevent duplicate application'),
        ('play','SIMULATE AND DISPLAY\nCalculate trajectory, collisions and score\nAnimate VGA, play audio, advance turn when appropriate')]
    for i,(id,label) in enumerate(steps):
        d.box(id,label,40,95+i*140,650,95)
        if i: d.edge(steps[i-1][0],id)
    d.box('invalid','INVALID CAPTURE\nReject the throw\nShow error / retry',790,515,270,95,'#fff8df')
    d.edge('process','invalid')
    d.box('disconnect','LINK LOSS\nCancel pending throw\nReconnect / resynchronize\nReturn to ready when valid',790,655,270,120,'#fff8df')
    d.edge('transfer','disconnect')
    d.box('note','Simplified lifecycle shared by the games. Menu actions use the same button outside capture mode.\nA rejected or interrupted capture does not become a valid scored throw.',40,925,1020,55,'#f5f1ff')
    d.save()

if __name__=='__main__':
    main()
    throw_lifecycle()
