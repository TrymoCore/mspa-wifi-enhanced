#pragma once

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

#define CMD_SET_UVC_ALT_1 0x10
#define CMD_SET_UVC_ALT_2 0x15

namespace esphome
{
  namespace mspa_wifi
  {
    class MspaWifi : public Component
    {
      class MspaCom
      {
      public:
        MspaCom(uart::UARTComponent *uart, const char* name)
        {
          uart_ = uart;
          name_ = name;
          package_start_ = millis();
        }
        void loop(void);

      protected:
        void fill_crc(uint8_t *packet);
        void send_packet(const uint8_t *packet);
        virtual void handle_packet(uint8_t *packet) = 0;
        const char *name_{nullptr};

      private:
        uart::UARTComponent *uart_;
        uint8_t packet_[4];

        enum class states
        {
          WAITING_FOR_START_BYTE,
          WAITING_FOR_PACKET_END,
        };
        enum states state_
        {
          states::WAITING_FOR_START_BYTE
        };
        int bytes_received_;
        uint32_t package_start_;
      };
      class MspaRemoteToBoxCom : public MspaCom
      {
      public:
        MspaRemoteToBoxCom(uart::UARTComponent *uart, MspaWifi *mspa, uint8_t uvc_command, const char *name)
          : MspaCom(uart, name)
        {
          mspa_ = mspa;
          uvc_command_ = uvc_command;
        }

        void set_target_water_temperature(float target);
        void send_output(uint8_t command, bool enabled);

      protected:
        void handle_packet(uint8_t *packet) override;

      private:
        MspaWifi *mspa_;

        uint8_t uvc_command_ = 0;
      };
      class MspaBoxToRemoteCom : public MspaCom
      {
      public:
        MspaBoxToRemoteCom(uart::UARTComponent *uart, MspaWifi *mspa, const char *name)
          : MspaCom(uart, name)
        {
          mspa_ = mspa;
        }

      protected:
        void handle_packet(uint8_t *packet) override;

      private:
        MspaWifi *mspa_;
      };

      typedef struct {
        bool heater;
        bool filter;
        bool bubble;
        bool ozone;
        bool uvc;
      } mspa_state_t;

      // Requests, last commands sent to the box, and the panel's own bits.
      // None of these is feedback from the relays.
      mspa_state_t requested_{};
      mspa_state_t actual_state_{};
      mspa_state_t remote_state_{};
      mspa_state_t panel_inhibit_{};

      SUB_SENSOR(water_temperature);
      SUB_BINARY_SENSOR(flow_in);
      SUB_BINARY_SENSOR(flow_out);
      SUB_BINARY_SENSOR(flow_error);
      SUB_BINARY_SENSOR(flow_data_error);

      SUB_SWITCH(filter_pump);
      SUB_SWITCH(heater);
      SUB_SWITCH(uvc);
      SUB_SWITCH(ozone);
      SUB_SWITCH(bubble);

    public:
      float get_setup_priority() const override { return setup_priority::PROCESSOR; }
      void setup() override;
      void on_shutdown() override;
      bool locked() const { return !ready_ || fault_ != Fault::NONE; }
      void reset_fault();
      void loop() override;

      void set_box_to_remote_uart(uart::UARTComponent *box_uart);
      void set_remote_to_box_uart(uart::UARTComponent *remote_uart);

      void set_target_water_temperature_number(number::Number *number) { this->target_water_temperature_number_ = number; }
      void set_uvc_command(int command) { this->uvc_command_ = command; }

      void set_target_water_temperature(float target);
      void set_bubble(bool enabled);

      void set_heater(bool enabled);
      void set_filter(bool enabled);
      void set_ozone(bool enabled);
      void set_uvc(bool enabled);

    private:
      enum class Fault : uint8_t { NONE = 0, NO_FLOW = 1, DATA = 2 };
      static constexpr uint32_t TRIP_MS = 15000;
      static constexpr uint32_t FRESH_MS = 3000;
      static constexpr uint32_t RETRY_OFF_MS = 1000;
      static constexpr uint32_t PREF_KEY = 0x544B4631u;  // Tekapo flow fault v1

      ESPPreferenceObject fault_pref_;
      Fault fault_{Fault::NONE};
      bool ready_{false};
      bool have_report_{false};
      bool telemetry_gap_{false};
      bool flow_ok_{false};  // only from an intact report after pump start
      uint32_t report_ms_{0};
      uint32_t no_flow_ms_{0};
      uint32_t retry_ms_{0};

      bool fresh_(uint32_t now) const { return have_report_ && now - report_ms_ < FRESH_MS; }
      void flow_report_(uint8_t flags);
      void check_flow_(uint32_t now);
      void trip_(Fault reason);
      bool store_fault_(Fault reason);
      void publish_fault_();
      void apply_(bool force = false);
      void request_water_load_(bool &load, bool enabled);
      uint8_t uvc_command_ = CMD_SET_UVC_ALT_2;

      number::Number *target_water_temperature_number_{nullptr};

      MspaBoxToRemoteCom *mspa_box_to_remote_{nullptr};
      MspaRemoteToBoxCom *mspa_remote_to_box_{nullptr};
    };
  }
}
