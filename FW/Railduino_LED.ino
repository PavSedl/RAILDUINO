/*
    Copyright (C) 2021  Ing. Pavel Sedlacek
    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.
    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.
    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/


/*
   UDP syntax:
   signals:
     DS18B20 1wire sensor packet:    rail1 1w2 2864fc3008082 25.44
     DS2438 1wire sensor packet:     rail1 1w1 2612c3102004f 25.44 1.23 0.12
   commands:
     rgb led command :               rail1 led2 rgb 255000127    // lowest byte is red color 0-255
     dim led command:                rail1 led5 dim 255           // dimming function 0-255
     blk led command:                rail1 led1 blk 255           // blink function 0-255
     analog output:                  rail1 ao2 255                // 0-255 = 0-10V
     reset command:                  rail1 rst                    
   default scan cycles:
     1wire cycle:                    30000 ms
     heart beat cycle(only RS485):   60000 ms
     LAN check (gateway ping):       10000 ms    // Ethernet module re-initialized after 3 failed pings in a row
   watchdog: 8 s, the board restarts when the main loop gets stuck

   MODBUS TCP commands: FC1 - FC16
   MODBUS RTU commands: FC3, FC6, FC16
   
   MODBUS register map (1 register = 2 bytes = 16 bits)
          register number            description
          0                          rgb output 1 - red color
          1                          rgb output 1 - green color
          2                          rgb output 1 - blue color
          3                          rgb output 1 - blink cycle value
          4                          rgb output 1 - brightness value
          ...
          85                         rgb output 16 - red color
          86                         rgb output 16 - green color
          87                         rgb output 16 - blue color
          88                         rgb output 16 - blink cycle value
          89                         rgb output 16 - brightness value
          
          90                         analog output 1 - pwm value  0-255
          ...
          101                        analog output 12 - pwm value  0-255
          
          110                        1wire ch.1 - U1WTVSL 1 Temp (value multiplied by 100)
          111                        1wire ch.1 - U1WTVSL 1 Hum (value multiplied by 100)
          112                        1wire ch.1 - U1WTVSL 1 Light (value multiplied by 100)
          110                        1wire ch.1 - U1WTVSL 2 Temp (value multiplied by 100)
          111                        1wire ch.1 - U1WTVSL 2 Hum (value multiplied by 100)
          112                        1wire ch.1 - U1WTVSL 2 Light (value multiplied by 100)
          ...
          140                        1wire ch.2 - U1WTVSL 1 Temp (value multiplied by 100)
          141                        1wire ch.2 - U1WTVSL 1 Hum (value multiplied by 100)
          142                        1wire ch.2 - U1WTVSL 1 Light (value multiplied by 100)
          140                        1wire ch.2 - U1WTVSL 2 Temp (value multiplied by 100)
          141                        1wire ch.2 - U1WTVSL 2 Hum (value multiplied by 100)
          142                        1wire ch.2 - U1WTVSL 2 Light (value multiplied by 100)
          ...
          
          170                         DS18B20 values (up to 10 sensors) 
   
   Combination of 1wire sensors must be up to 10pcs maximum
   
   using RS485 the UDP syntax must have \n symbol at the end of the command line
     
*/

//#define dbg(x) Serial.print(x);
#define dbg(x) ;
//#define dbgln(x) Serial.println(x);
#define dbgln(x) ;

#define ver 1.1

#include <SimpleModbusSlave.h>
#include <OneWire.h>
#include <DS2438.h>
#include <Ethernet.h>
#include <EthernetUdp.h>
#include <MgsModbus.h>
#include <FastLED.h>
#include <utility/w5100.h>
#include <avr/wdt.h>

byte mac[] = {0xDE, 0xAD, 0xBE, 0xEF, 0xFE, 0};
unsigned int listenPort = 44444;
unsigned int sendPort = 55554;
unsigned int remPort = 55555;
IPAddress listenIpAddress;
IPAddress sendIpAddress(255, 255, 255, 255);

#define rgbOutFirstByte 0
#define anaOutFirstByte 90
#define oneWireTempByte 110
#define oneWireVadByte 111
#define oneWireVsensByte 112
#define oneWireDS18B20Byte 170
#define UDP_TX_PACKET_MAX_SIZE 48
#define inputPacketBufferSize UDP_TX_PACKET_MAX_SIZE
char inputPacketBuffer[UDP_TX_PACKET_MAX_SIZE];
#define outputPacketBufferSize 100
char outputPacketBuffer[outputPacketBufferSize];

EthernetUDP udpRecv;
EthernetUDP udpSend;

#define oneWireCycle 60000
#define oneWireSubCycle 5000
#define heartBeatCycle 60000
#define statusLedTimeOn 50
#define statusLedTimeOff 990
#define blinkTimePer 500
#define commLedTimeOn 50
#define commLedTimeOff 50
#define debouncingTime 5
#define serial3TxControl 16

#define NUM_LEDS 1
#define numOfLEDControllers 16
byte ledRGBValue[numOfLEDControllers][3] = {{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0},{0, 0, 0}};
float ledBlkCycValue[numOfLEDControllers] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
byte ledDimValue[numOfLEDControllers] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
CRGB leds[NUM_LEDS];

#define numOfAnaOuts 12
int anaOutPins[numOfAnaOuts] = {44, 45, 46, 2, 3, 5, 6, 7, 8, 9, 11, 12};
#define numOfDipSwitchPins 7
int dipSwitchPins[numOfDipSwitchPins] = {57, 58, 59, 62, 56, 55, 54};
#define numOfLedPins 2
int ledPins[numOfLedPins] = {13, 17};
int boardAddress = 0;
int ethOn = 0;
int rtuOn = 0;
long baudRate = 115200;
int serial3TxDelay = 10;
int serial3TimeOut = 20;
bool ticTac = 0;

String boardAddressStr;
String boardAddressRailStr;
String railStr = "rail";
String ledStr = "led";
#define numOfLedCmds 3
String ledCmdsStr[numOfLedCmds] = {"rgb","dim","blk"};
String anaOutStr = "ao";
String rstStr = "rst";
String heartBeatStr = "hb";
String anaOutCommand[numOfAnaOuts];
String ledCommand[numOfLEDControllers];

class Timer {
  private:
    unsigned long timestampLastHitMs;
    unsigned long sleepTimeMs;
  public:
    boolean isOver();
    void sleep(unsigned long sleepTimeMs);
};

boolean Timer::isOver() {
    if (millis() - timestampLastHitMs < sleepTimeMs) {
        return false;
    }
    timestampLastHitMs = millis();
    return true;
}

void Timer::sleep(unsigned long sleepTimeMs) {
    this->sleepTimeMs = sleepTimeMs;
    timestampLastHitMs = millis();
}

Timer statusLedTimerOn;
Timer statusLedTimerOff;
Timer oneWireTimer;
Timer oneWireSubTimer;
Timer analogTimer;
Timer heartBeatTimer;
Timer checkEthernetTimer;

// Ethernet robustness (ported from Railduino FW 2.1)
#define dhcpTimeout 3000         // DHCP request timeout (ms) - must stay well below watchdog time (8 s)
#define dhcpResponseTimeout 1500 // DHCP response timeout (ms)
#define dhcpRetryDelay 60000     // Delay between DHCP retries after failure (ms)
#define checkEthernetCycle 10000 // LAN check (gateway ping) cycle (ms)
#define pingTimeout 1000         // Gateway ping reply timeout (ms)
#define pingFailLimit 3          // Failed gateway pings in a row before Ethernet module re-init
bool dhcpSuccess = false;
IPAddress ethIP, ethSubnet, ethGateway, ethDns; // last known IP configuration (restored after re-init)

MgsModbus Mb;

OneWire ds[2] = {64, 63};
DS2438 ds2438[2] = {&ds[0], &ds[1]};
byte oneWireData[12];
byte oneWireAddr[8];

#define maxSensors 10
byte readstage = 0, resolution = 11;
byte sensors[maxSensors][8], DS2438count[2], DS18B20count[2];
byte sensors2438[2][maxSensors][8], sensors18B20[2][maxSensors][8];
float tempDS2438_1, tempDS2438_2;
float voltDS2438_1, voltDS2438_2;
float currDS2438_1, currDS2438_2;

void setup() {
    // Watchdog stays enabled after a watchdog reset - disable it until setup is done
    MCUSR = 0;
    wdt_disable();

    memset(Mb.MbData, 0, sizeof(Mb.MbData));
    
    Serial.begin(9600);  
   
    dbg("Railduino firmware version: ");
    dbgln(ver);
    
    for (int i = 0; i < numOfLEDControllers; i++) {
        ledCommand[i] = ledStr + String(i + 1, DEC);
     }

    FastLED.addLeds<WS2811,29,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,27,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,25,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,23,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,21,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,20,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,19,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,18,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,47,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,48,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,49,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,69,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,68,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,67,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,66,RGB>(leds, NUM_LEDS);
    FastLED.addLeds<WS2811,65,RGB>(leds, NUM_LEDS);

    for (int i = 0; i < numOfLEDControllers; i++) {
        Mb.MbData[rgbOutFirstByte + i * 5 + 3] = ledDimValue[i];
    }

    for (int i = 0; i < numOfAnaOuts; i++) {
        pinMode(anaOutPins[i], OUTPUT);
        anaOutCommand[i] = anaOutStr + String(i + 1, DEC);
    }

    for (int i = 0; i < numOfLedPins; i++) {
        pinMode(ledPins[i], OUTPUT);
    }

    statusLedTimerOn.sleep(statusLedTimeOn);
    statusLedTimerOff.sleep(statusLedTimeOff);
    heartBeatTimer.sleep(heartBeatCycle);
 
    for (int i = 0; i < 4; i++) {
        pinMode(dipSwitchPins[i], INPUT);
        if (!digitalRead(dipSwitchPins[i])) { boardAddress |= (1 << i); }
    }

    pinMode(dipSwitchPins[4], INPUT);
    if (!digitalRead(dipSwitchPins[4]))  { ethOn = 1; dbgln("Ethernet ON");} else { ethOn = 0; dbgln("Ethernet OFF");}

    pinMode(dipSwitchPins[5], INPUT); 
    if (!digitalRead(dipSwitchPins[5]))  { rtuOn = 1; dbgln("485 RTU ON ");} else { rtuOn = 0; dbgln("485 RTU OFF");}
    
    dbg(baudRate);
    dbg(" Bd, Tx Delay: ");
    dbg(serial3TxDelay);
    dbg(" ms, Timeout: ");
    dbg(serial3TimeOut);
    dbgln(" ms");
            
    boardAddressStr = String(boardAddress);  
    boardAddressRailStr = railStr + String(boardAddress);

    if (ethOn) {
      mac[5] = (0xED + boardAddress);
      listenIpAddress = IPAddress(192, 168, 150, 150 + boardAddress);
      // Short DHCP timeouts instead of the default 60 s: with the watchdog on, the main loop must not block
      // for long, and DHCP renewal in IPrenew() uses the same timeouts.
      for (int i = 0; i < 3 && !dhcpSuccess; i++) {
        dhcpSuccess = Ethernet.begin(mac, dhcpTimeout, dhcpResponseTimeout);
      }
      if (dhcpSuccess) {
        saveEthConfig();
      } else {
        dbgln("Failed to configure Ethernet using DHCP, using Static Mode, DHCP retried in background");
        Ethernet.begin(mac, listenIpAddress);
      }
      checkEthernetTimer.sleep(checkEthernetCycle);
         
      udpRecv.begin(listenPort);
      udpSend.begin(sendPort);

      dbg("IP: ");
      printIPAddress();
      dbgln();
    }




    Serial3.begin(baudRate);
    Serial3.setTimeout(serial3TimeOut);
    pinMode(serial3TxControl, OUTPUT);
    digitalWrite(serial3TxControl, 0);

    if (rtuOn) {
      modbus_configure(&Serial3, baudRate, SERIAL_8N1, boardAddress, serial3TxControl, sizeof(Mb.MbData), Mb.MbData); 
    }
    
    dbg("Address: ");
    dbgln(boardAddressStr);

    lookUpSensors();

    wdt_enable(WDTO_8S);
}

void loop() {

    wdt_reset();
    
    processCommands();
    
    processOnewire();

    statusLed();

    setLedsShow();

    setAnaOut();
       
    if (ethOn) {
      Mb.MbsRun();
      IPrenew();
      if (checkEthernetTimer.isOver()) {
        checkEthernet();
        checkEthernetTimer.sleep(checkEthernetCycle);
      }
    }

    if (rtuOn) {modbus_update(); heartBeat();}   

}

void (* resetFunc) (void) = 0; 

// Maintain Ethernet connection - DHCP lease renewal and retries (each attempt blocks up to dhcpTimeout).
// The default 60 s DHCP timeout used to freeze the whole board (LEDs, commands) while the DHCP server was down.
void IPrenew()
{
  static unsigned long nextMaintain = 0;
  if ((long)(millis() - nextMaintain) < 0) return;
  nextMaintain = millis() + 1000;
  wdt_reset();
  byte rtnVal = Ethernet.maintain();
  switch(rtnVal) {
       case 1: dbgln(F("DHCP renew fail"));
               nextMaintain = millis() + dhcpRetryDelay;
               break;
       case 2: dbgln(F("DHCP renew ok"));
               dhcpSuccess = true;
               saveEthConfig();
               break;
       case 3: dbgln(F("DHCP rebind fail"));
               nextMaintain = millis() + dhcpRetryDelay;
               break;
       case 4: dbgln(F("DHCP rebind ok"));
               dhcpSuccess = true;
               saveEthConfig();
               break;
  }
}

// Store current IP configuration for restoring after Ethernet module re-init
void saveEthConfig()
{
  ethIP = Ethernet.localIP();
  ethSubnet = Ethernet.subnetMask();
  ethGateway = Ethernet.gatewayIP();
  ethDns = Ethernet.dnsServerIP();
}

// Re-initialize Ethernet module and restore last known IP configuration (LED and output states are kept).
// FW 2.1 pulses the module reset pin (D4) - the LED board wiring of that pin is not confirmed,
// so a software reset of the W5100 is used instead (MR register, socket buffers stay at the default 2 kB).
void resetEthernetModule()
{
  udpRecv.stop();
  udpSend.stop();
  if (W5100.getChip() == 51) {
    SPI.beginTransaction(SPI_ETHERNET_SETTINGS);
    W5100.writeMR(0x80);
    for (byte i = 0; i < 20 && W5100.readMR() != 0; i++) delay(1);
    SPI.endTransaction();
  }
  Ethernet.begin(mac, ethIP, ethDns, ethGateway, ethSubnet);
  udpRecv.begin(listenPort);
  udpSend.begin(sendPort);
  dbgln(F("Ethernet module re-initialized"));
}

// Copy data to (tx) or from (rx) socket buffer of W5x00 chip, handles circular buffer wrap
void w5xBufferCopy(uint8_t s, uint16_t ptr, uint8_t *buf, uint16_t len, bool tx)
{
  uint16_t offset = ptr & W5100.SMASK;
  uint16_t base = tx ? W5100.SBASE(s) : W5100.RBASE(s);
  uint16_t first = (W5100.hasOffsetAddressMapping() || offset + len <= W5100.SSIZE) ? len : W5100.SSIZE - offset;
  if (tx) W5100.write(base + offset, buf, first); else W5100.read(base + offset, buf, first);
  if (first < len) {
    if (tx) W5100.write(base, buf + first, len - first); else W5100.read(base, buf + first, len - first);
  }
}

// Find a free (closed) socket of W5x00 chip, returns MAX_SOCK_NUM if all are in use
uint8_t findFreeSocket()
{
  uint8_t maxSock = (W5100.getChip() == 51) ? 4 : MAX_SOCK_NUM;
  uint8_t s;
  SPI.beginTransaction(SPI_ETHERNET_SETTINGS);
  for (s = 0; s < maxSock; s++) {
    if (W5100.readSnSR(s) == SnSR::CLOSED) break;
  }
  SPI.endTransaction();
  return s < maxSock ? s : MAX_SOCK_NUM;
}

// Send ICMP echo request (ping) to the gateway via raw socket, returns true if echo reply arrives in time
// (same as FW 2.1)
bool pingGateway()
{
  static uint16_t pingSeq = 0;
  bool replied = false;

  // W5100 has only 4 sockets - if all are in use, close UDP receiver for the time of the ping
  bool udpRecvClosed = false;
  uint8_t s = findFreeSocket();
  if (s == MAX_SOCK_NUM) {
    udpRecv.stop();
    udpRecvClosed = true;
    s = findFreeSocket();
  }
  if (s == MAX_SOCK_NUM) { // still no free socket - skip this check
    dbgln(F("Gateway ping skipped - no free socket"));
    if (udpRecvClosed) udpRecv.begin(listenPort);
    return true;
  }

  SPI.beginTransaction(SPI_ETHERNET_SETTINGS);
  W5100.writeSnMR(s, SnMR::IPRAW);
  W5100.writeSnPROTO(s, IPPROTO::ICMP);
  W5100.writeSnIR(s, 0xFF);
  W5100.execCmdSn(s, Sock_OPEN);

  // ICMP echo request: type 8, code 0, checksum, identifier "RD", sequence, payload
  pingSeq++;
  uint8_t packet[12] = {8, 0, 0, 0, 'R', 'D', (uint8_t)(pingSeq >> 8), (uint8_t)pingSeq, 'p', 'i', 'n', 'g'};
  uint32_t sum = 0;
  for (byte i = 0; i < sizeof(packet); i += 2) sum += ((uint16_t)packet[i] << 8) | packet[i + 1];
  while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
  sum = ~sum;
  packet[2] = sum >> 8;
  packet[3] = sum & 0xFF;

  uint8_t gw[4] = {ethGateway[0], ethGateway[1], ethGateway[2], ethGateway[3]};
  W5100.writeSnDIPR(s, gw);
  uint16_t txPtr = W5100.readSnTX_WR(s);
  w5xBufferCopy(s, txPtr, packet, sizeof(packet), true);
  W5100.writeSnTX_WR(s, txPtr + sizeof(packet));
  W5100.execCmdSn(s, Sock_SEND);

  unsigned long start = millis();
  while (!replied && millis() - start < pingTimeout) {
    if (W5100.readSnIR(s) & SnIR::TIMEOUT) break; // gateway did not answer ARP
    if (W5100.readSnRX_RSR(s) < 6) continue;
    // Received packet: 4 bytes source IP + 2 bytes length + ICMP message
    uint16_t rxPtr = W5100.readSnRX_RD(s);
    uint8_t reply[6 + sizeof(packet)];
    w5xBufferCopy(s, rxPtr, reply, sizeof(reply), false);
    uint16_t len = ((uint16_t)reply[4] << 8) | reply[5];
    replied = len >= 8 && reply[6] == 0 && reply[10] == 'R' && reply[11] == 'D' && reply[12] == packet[6] && reply[13] == packet[7];
    W5100.writeSnRX_RD(s, rxPtr + 6 + len);
    W5100.execCmdSn(s, Sock_RECV);
  }
  W5100.execCmdSn(s, Sock_CLOSE);
  W5100.writeSnIR(s, 0xFF);
  SPI.endTransaction();
  if (udpRecvClosed) udpRecv.begin(listenPort);
  return replied;
}

// Check the Ethernet module - ping the gateway, re-initialize the module after repeated failures
void checkEthernet()
{
  static byte pingFailCount = 0;
  if (!dhcpSuccess) return; // no IP yet, DHCP retries are handled by IPrenew()
  if (Ethernet.localIP()[0] == 0) { // module lost its configuration (spontaneous reset)
    dbgln(F("Ethernet module lost configuration, re-initializing."));
    resetEthernetModule();
    pingFailCount = 0;
    return;
  }
  saveEthConfig();
  if (pingGateway()) {
    pingFailCount = 0;
    return;
  }
  pingFailCount++;
  dbgln("Gateway ping failed: " + String(pingFailCount));
  if (pingFailCount >= pingFailLimit) {
    dbgln(F("Gateway unreachable, re-initializing Ethernet module."));
    resetEthernetModule();
    pingFailCount = 0;
  }
}

void printIPAddress()
{
  for (byte thisByte = 0; thisByte < 4; thisByte++) {
    dbg(Ethernet.localIP()[thisByte]);
    dbg(".");
  }
}

void heartBeat() {
    if (!heartBeatTimer.isOver()) { 
      return;
    }  
    
    heartBeatTimer.sleep(heartBeatCycle);
    if (ticTac) {
      sendMsg(heartBeatStr + " 1");
      ticTac = 0;
    } else {
      sendMsg(heartBeatStr + " 0");
      ticTac = 1;
    }   
}

void statusLed() {
    if (statusLedTimerOff.isOver()) { 
       statusLedTimerOn.sleep(statusLedTimeOn);
       statusLedTimerOff.sleep(statusLedTimeOff);
       digitalWrite(ledPins[0],HIGH);  
    }  
    if (statusLedTimerOn.isOver()) { digitalWrite(ledPins[0],LOW);} 
}

String oneWireAddressToString(byte addr[]) {
    String s = "";
    for (int i = 0; i < 8; i++) {
        s += String(addr[i], HEX);
    }
    return s;
}

void lookUpSensors(){
  for (int i = 0; i < 2; i++) {
    byte j=0, k=0, l=0, m=0;
    // j < maxSensors: sensors[] has maxSensors rows, "<=" wrote past its end with 11+ devices on the bus
    while ((j < maxSensors) && (ds[i].search(sensors[j]))){
      // "!crc8(...) != x" compared 0/1 with the CRC byte, so almost every address passed the check
      if (OneWire::crc8(sensors[j], 7) == sensors[j][7]){
          if (sensors[j][0] == 38){
            for (l=0;l<8;l++){ sensors2438[i][k][l]=sensors[j][l]; }  
            k++;  
          } else {
            for (l=0;l<8;l++){ sensors18B20[i][m][l]=sensors[j][l]; }
            m++;
            dssetresolution(ds[i],sensors[j],resolution);
          }
      }
      j++;
    }
    DS2438count[i] = k;
    DS18B20count[i] = m;
    dbgln("1-wire bus " + String(i+1) + " DS2438 sensors found: " + String(DS2438count[i]) + ", DS18B20 sensors found: " + String(DS18B20count[i]));
  }
}

void dssetresolution(OneWire ow, byte addr[8], byte resolution) {
  byte resbyte = 0x1F;
  if (resolution == 12){ resbyte = 0x7F; }
  else if (resolution == 11) { resbyte = 0x5F; }
  else if (resolution == 10) { resbyte = 0x3F; }

  ow.reset();
  ow.select(addr);
  ow.write(0x4E);         
  ow.write(0);            
  ow.write(0);            
  ow.write(resbyte);      
  ow.write(0x48);         
}

void dsconvertcommand(OneWire ow, byte addr[8]){
  ow.reset();
  ow.select(addr);
  ow.write(0x44,1);       
}

float dsreadtemp(OneWire ow, byte addr[8]) {
  int i;
  byte data[12];
  float celsius;
  ow.reset();
  ow.select(addr);
  ow.write(0xBE);         
  for ( i = 0; i < 9; i++) {
    data[i] = ow.read();
  }
  if (OneWire::crc8(data, 8) != data[8]) return NAN; // read error (noise, sensor disconnected)

  int16_t TReading = (data[1] << 8) | data[0];  
  celsius = 0.0625 * TReading;
  return celsius;
}


void processOnewire() {
  
   static byte oneWireState = 0;
   static byte oneWireCnt = 0;
     
   switch(oneWireState)
   {
   case 0:
     if (!oneWireTimer.isOver()) {
        return;
     }
     oneWireTimer.sleep(oneWireCycle);   
     oneWireSubTimer.sleep(oneWireSubCycle);   
     
     oneWireCnt = 0;
     oneWireState++;
     break;
   case 1:
     if (!oneWireSubTimer.isOver()) {
       return;
     }
       if ((oneWireCnt < DS2438count[0])){          
          ds2438[0].begin();
          ds2438[0].update(sensors2438[0][oneWireCnt]);
           if (!ds2438[0].isError()) {
             tempDS2438_1 = ds2438[0].getTemperature();
             voltDS2438_1 = ds2438[0].getVoltage(DS2438_CHA);
             currDS2438_1 = ds2438[0].getVoltage(DS2438_CHB);
             Mb.MbData[oneWireTempByte + (oneWireCnt*3)] = tempDS2438_1*100; 
             Mb.MbData[oneWireVadByte + (oneWireCnt*3)] = voltDS2438_1*100; 
             Mb.MbData[oneWireVsensByte + (oneWireCnt*3)] = currDS2438_1*100; 
             sendMsg("1w1 " + oneWireAddressToString(sensors2438[0][oneWireCnt]) + " " + String(tempDS2438_1, 2) + " " + String(voltDS2438_1, 2) + " " + String(currDS2438_1, 3));
          }
        oneWireCnt++;
        } else {
        oneWireCnt = 0;
        oneWireState++;
        }
     break;
   case 2:
     if (!oneWireSubTimer.isOver()) {
       return;
     }
       if ((oneWireCnt < DS2438count[1])){          
          ds2438[1].begin();
          ds2438[1].update(sensors2438[1][oneWireCnt]);
          if (!ds2438[1].isError()) {
             tempDS2438_2 = ds2438[1].getTemperature();
             voltDS2438_2 = ds2438[1].getVoltage(DS2438_CHA);
             currDS2438_2 = ds2438[1].getVoltage(DS2438_CHB);
             Mb.MbData[oneWireTempByte + maxSensors*3 + (oneWireCnt*3)] = tempDS2438_2*100; 
             Mb.MbData[oneWireVadByte + maxSensors*3 + (oneWireCnt*3)] = voltDS2438_2*100; 
             Mb.MbData[oneWireVsensByte + maxSensors*3 +(oneWireCnt*3)] = currDS2438_2*100; 
             sendMsg("1w2 " + oneWireAddressToString(sensors2438[1][oneWireCnt]) + " " + String(tempDS2438_2, 2) + " " + String(voltDS2438_2, 2) + " " + String(currDS2438_2, 3));
          }
        oneWireCnt++;
        } else {
        oneWireCnt = 0;
        oneWireState++;
        }
     break;
   case 3:
     if (!oneWireSubTimer.isOver()) {
        return;
     }
      if ((oneWireCnt < DS18B20count[0])){  
        dsconvertcommand(ds[0],sensors18B20[0][oneWireCnt]);            
        oneWireCnt++;
      } else {
       oneWireCnt = 0;
       oneWireState++;
      }
     break;
   case 4:
     if (!oneWireSubTimer.isOver()) {
        return;
     }
      if ((oneWireCnt < DS18B20count[0])){
           // read once - the value sent over UDP and the one in Modbus must be the same reading
           float temp = dsreadtemp(ds[0],sensors18B20[0][oneWireCnt]);
           if (!isnan(temp)) {
             Mb.MbData[oneWireDS18B20Byte + oneWireCnt] = temp*100;
             sendMsg("1w1 " + oneWireAddressToString(sensors18B20[0][oneWireCnt]) + " " + String(temp, 2));
           } else {
             dbgln("1-wire read error: " + oneWireAddressToString(sensors18B20[0][oneWireCnt]));
           }
           oneWireCnt++;
      } else {
        // continue with DS18B20 on bus 2 (states 5 and 6), they were never read before
        oneWireCnt = 0;
        oneWireState++;
      }
     break;
   case 5:
     if (!oneWireSubTimer.isOver()) {
        return;
     }
      if ((oneWireCnt < DS18B20count[1])){  
        dsconvertcommand(ds[1],sensors18B20[1][oneWireCnt]);            
        oneWireCnt++;
      } else {
       oneWireCnt = 0;
       oneWireState++;
      }
     break;
   case 6:
     if (!oneWireSubTimer.isOver()) {
        return;
     }
      if ((oneWireCnt < DS18B20count[1])){
           float temp = dsreadtemp(ds[1],sensors18B20[1][oneWireCnt]);
           if (!isnan(temp)) {
             Mb.MbData[oneWireDS18B20Byte + maxSensors + oneWireCnt] = temp*100;
             sendMsg("1w2 " + oneWireAddressToString(sensors18B20[1][oneWireCnt]) + " " + String(temp, 2));
           } else {
             dbgln("1-wire read error: " + oneWireAddressToString(sensors18B20[1][oneWireCnt]));
           }
         oneWireCnt++;
      } else {
        oneWireState = 0;
      }
    break;
  }
}

void sendMsg(String message) {
    message = railStr + boardAddressStr + " " + message;
    message.toCharArray(outputPacketBuffer, outputPacketBufferSize);
   
    digitalWrite(ledPins[1],HIGH);
    
    if (ethOn) {
      udpSend.beginPacket(sendIpAddress, remPort);
      udpSend.write(outputPacketBuffer, message.length());
      udpSend.endPacket();
    }

    if (!rtuOn) {
    digitalWrite(serial3TxControl, HIGH);     
    Serial3.print(message + "\n");
    delay(serial3TxDelay);    
    digitalWrite(serial3TxControl, LOW);
    }
     
    digitalWrite(ledPins[1],LOW);
    
    dbg("Sending packet: ");
    dbgln(message);
}


void setLedsShow() {
    for (int i = 0; i < numOfLEDControllers; i++) {
       fill_solid(leds, 1,  CRGB( Mb.MbData[rgbOutFirstByte + i*5], Mb.MbData[rgbOutFirstByte + i*5 + 1], Mb.MbData[rgbOutFirstByte + i*5 + 2]));
       if (Mb.MbData[rgbOutFirstByte + i * 5 + 4] > 0) { 
          FastLED[i].showLeds((exp(sin(millis()/(float)Mb.MbData[rgbOutFirstByte + i * 5 + 4]*PI)) - 0.36787944) * 108.0 * Mb.MbData[rgbOutFirstByte + i * 5 + 3] / 255);
       } else {
          FastLED[i].showLeds(Mb.MbData[rgbOutFirstByte + i * 5 + 3]);
       }
    }
}

void setAnaOut() {
    for (int i = 0; i < numOfAnaOuts; i++) {
       analogWrite(anaOutPins[i], Mb.MbData[anaOutFirstByte + i]);
    }
   
}

boolean receivePacket(String *cmd) {

    if (!rtuOn) {
      while (Serial3.available() > 0) {    
        *cmd = Serial3.readStringUntil('\n'); 
        if (cmd->startsWith(boardAddressRailStr)) {
          cmd->replace(boardAddressRailStr, "");
          cmd->trim();
          return true;
        }   
      }   
    }
    
    if (ethOn) {
      int packetSize = udpRecv.parsePacket();
      if (packetSize) {
        memset(inputPacketBuffer, 0, sizeof(inputPacketBuffer));
        udpRecv.read(inputPacketBuffer, inputPacketBufferSize);
        *cmd = String(inputPacketBuffer);
        if (cmd->startsWith(boardAddressRailStr)) {
            cmd->replace(boardAddressRailStr, "");
            cmd->trim();
            return true;
        }
      }
    }
   
    return false;
}


void processCommands() {
    String cmd;
     
 
    if (receivePacket(&cmd)) {
        dbg("Received packet: ")
        dbgln(cmd);
        digitalWrite(ledPins[1],HIGH);
        if (cmd.startsWith(ledStr)) {
            String ledControllerStr = cmd.substring(0,ledStr.length() + 2);
            ledControllerStr.trim();
            for (int i = 0; i < numOfLEDControllers; i++) {
               if (ledControllerStr == ledCommand[i]) {
                String ledCmdStr = cmd.substring(ledStr.length() + 2, ledStr.length() + 6);
                ledCmdStr.trim();
                if (ledCmdStr == ledCmdsStr[0]) {   // rgb command
                  String ledRGBValue = cmd.substring(ledStr.length() + 6, ledStr.length() + 16);
                  ledRGBValue.trim();
                  byte blue = ledRGBValue.toInt() / 1000000;
                  byte green = (ledRGBValue.toInt() % 1000000) / 1000;
                  byte red = (ledRGBValue.toInt() % 1000000) % 1000;  
                  Mb.MbData[rgbOutFirstByte + i * 5] = red;
                  Mb.MbData[rgbOutFirstByte + i * 5 + 1] = green;
                  Mb.MbData[rgbOutFirstByte + i * 5 + 2] = blue;
                  dbgln("Writing to LED output " + String(i + 1) + " RGB value " + String(red) + " " + String(green) + " " + String(blue));
                 } else if (ledCmdStr == ledCmdsStr[1]) {  // dim command
                  // value = rest of the command (same parsing as blk)
                  String ledDimVal = cmd.substring(ledStr.length() + 6);
                  ledDimVal.trim();
                  Mb.MbData[rgbOutFirstByte + i * 5 + 3] = constrain(ledDimVal.toInt(), 0, 255);
                  dbgln("Writing to LED output " + String(i + 1) + " DIM value " + String(Mb.MbData[rgbOutFirstByte + i * 5 + 3]));
                } else if (ledCmdStr == ledCmdsStr[2]) {  // blink command
                  // value = rest of the command: the fixed end index cut the 4th digit on led10 - led16 ("led12 blk 1000" set 100 ms)
                  String ledBlkVal = cmd.substring(ledStr.length() + 6);
                  ledBlkVal.trim();
                  Mb.MbData[rgbOutFirstByte + i * 5 + 4] = constrain(ledBlkVal.toInt(), 0, 9999);
                  dbgln("Writing to LED output " + String(i + 1) + " BLINK cycle value " + String(Mb.MbData[rgbOutFirstByte + i * 5 + 4]) + " ms");
                } 
               } 
            }
        } else if (cmd.startsWith(anaOutStr)) {
            String anaOutValue = cmd.substring(anaOutStr.length() + 2);
            anaOutValue.trim();
            for (int i = 0; i < numOfAnaOuts; i++) {
                String anaOutCmd = cmd.substring(0,anaOutStr.length() + 2);
                anaOutCmd.trim();
                if (anaOutCmd == anaOutCommand[i]) {
                    Mb.MbData[anaOutFirstByte + i] = anaOutValue.toInt();
                    dbgln("Writing to analog output " + String(i+1) + " value " + String(anaOutValue.toInt()));
                } 
            }
        } else if (cmd.startsWith(rstStr)) {
            // documented in the header but was not implemented (same as FW 2.1)
            dbgln("Reset command received");
            resetFunc();
        } 
        digitalWrite(ledPins[1],LOW);
      }
 }
