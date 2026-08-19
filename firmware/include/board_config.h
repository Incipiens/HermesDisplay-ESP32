// board definition for the Elecrow CrowPanel 1.46" HMI
// ESP32-S3 Rotary Display
//
// Pin assignments and the panel driver class are taken from Elecrow's own
// examples

#pragma once

#include <Arduino.h>
#include <LovyanGFX.hpp>

#include "panel_jd9855.h"

namespace Board {

// display
constexpr int PinLcdSclk = 10;
constexpr int PinLcdMosi = 11;
constexpr int PinLcdDc   = 3;
constexpr int PinLcdCs   = 9;
constexpr int PinLcdRst  = 14;
constexpr int PinBacklight = 46;

// two GPIOs gate the display power rails
constexpr int PinPanelPower1 = 1;
constexpr int PinPanelPower2 = 2;

// touch
constexpr int PinTouchSda = 6;
constexpr int PinTouchScl = 7;
constexpr int PinTouchInt = 5;
constexpr int PinTouchRst = 13;
constexpr uint8_t TouchAddress = 0x15;

// rotary
constexpr int PinEncoderA = 45;
constexpr int PinEncoderB = 42;
constexpr int PinEncoderSw = 41; // active low

// leds
constexpr int PinPowerLed = 40; // active low
constexpr int PinRingData = 48;
constexpr int PinRingPower = 17; // must be HIGH before the ring will light
constexpr int RingLedCount = 8;

// GPIO 43 is a demo "bulb" LED on this board but is also UART0 TX. 

// display
constexpr int ScreenWidth = 360;
constexpr int ScreenHeight = 360;
constexpr int ScreenRadius = 180;

// inscribed square
constexpr int SafeRadius = 150;

// protocol lims
constexpr uint8_t MaxCards = 10;
constexpr size_t MaxDeckBytes = 16384;
constexpr size_t MaxBlobBytes = 262144;
constexpr uint16_t MaxCachedBlobs = 64;
constexpr uint16_t HttpPort = 80;
constexpr uint16_t WebSocketPort = 81;

constexpr const char* FirmwareVersion = "1.0.0";
constexpr const char* ServiceType  = "hermesdisplay";
constexpr const char* BlobDir = "/b";

// lovyan
class Display : public lgfx::LGFX_Device {
  Panel_JD9855 _panel;
  lgfx::Bus_SPI _bus;

 public:
  Display() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read = 20000000;
      cfg.spi_3wire = true;
      cfg.use_lock = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = PinLcdSclk;
      cfg.pin_mosi = PinLcdMosi;
      cfg.pin_miso = -1;
      cfg.pin_dc = PinLcdDc;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs  = PinLcdCs;
      cfg.pin_rst = PinLcdRst;
      cfg.pin_busy = -1;
      cfg.memory_width = ScreenWidth;
      cfg.memory_height = ScreenHeight;
      cfg.panel_width = ScreenWidth;
      cfg.panel_height = ScreenHeight;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      cfg.offset_rotation = 0;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits  = 1;
      cfg.readable = false;
      cfg.invert = false;
      cfg.rgb_order = true;
      cfg.dlen_16bit = false;
      cfg.bus_shared = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};

}
