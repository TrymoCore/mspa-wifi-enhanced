#include "mspa_wifi.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#define MSPA_START_BYTE 0xA5
#define MSPA_PACKET_LEN 4
#define MAX_PACKET_TIME_MS 100

#define CMD_TEMP_REPORT 0x06
#define CMD_FLOW_REPORT 0x08
#define CMD_TIMER_REPORT 0x0B

#define CMD_SET_HEATER 0x01
#define CMD_SET_FILTER 0x02
#define CMD_SET_BUBBLE 0x03
#define CMD_SET_TARGET_TEMP 0x04
#define CMD_SET_OZONE 0x0E
#define TAG "MspaWifi"

namespace esphome
{
  namespace mspa_wifi
  {
    void MspaWifi::set_box_to_remote_uart(uart::UARTComponent *box_uart) {
      mspa_box_to_remote_ = new MspaBoxToRemoteCom(box_uart, this, "-->");
    }

    void MspaWifi::set_remote_to_box_uart(uart::UARTComponent *remote_uart) {
      mspa_remote_to_box_ = new MspaRemoteToBoxCom(remote_uart, this, uvc_command_, "<--");
    }

    void MspaWifi::MspaCom::fill_crc(uint8_t *packet)
    {
      uint8_t crc = 0;
      for (int i = 0; i < (MSPA_PACKET_LEN - 1); i++)
      {
        crc += packet[i];
      }
      packet[3] = crc;
    }

    void MspaWifi::setup() {
      fault_pref_ = global_preferences->make_preference<uint8_t>(PREF_KEY, true);
      uint8_t saved = 0;
      if (fault_pref_.load(&saved) && saved != 0)
        fault_ = saved == static_cast<uint8_t>(Fault::NO_FLOW) ? Fault::NO_FLOW : Fault::DATA;
      // Do not restore running loads, even if a climate restore requested heat.
      requested_ = {};
      // A panel which stayed powered can repeat an old ON after an ESP reboot.
      // Establish a neutral baseline before treating ON as a request.
      panel_inhibit_.filter = true;
      retry_ms_ = millis();
      apply_(true);
      ready_ = true;
      publish_fault_();
      if (locked()) ESP_LOGE(TAG, "Gespeicherte Durchflusssperre aktiv");
    }

    void MspaWifi::on_shutdown() {
      ready_ = false;
      requested_ = {};
      apply_(true);
    }

    void MspaWifi::publish_fault_() {
      flow_error_binary_sensor_->publish_state(fault_ == Fault::NO_FLOW);
      flow_data_error_binary_sensor_->publish_state(fault_ == Fault::DATA);
    }

    bool MspaWifi::store_fault_(Fault reason) {
      const auto code = static_cast<uint8_t>(reason);
      if (fault_pref_.save(&code) && global_preferences->sync()) return true;
      ESP_LOGE(TAG, "Fehlerspeicher konnte nicht geschrieben werden");
      return false;
    }

    void MspaWifi::trip_(Fault reason) {
      fault_ = reason;  // Block re-entrant commands before publishing anything.
      requested_ = {};
      flow_ok_ = false;
      retry_ms_ = millis();
      apply_(true);
      store_fault_(reason);
      publish_fault_();
      ESP_LOGE(TAG, "%s: alles AUS. Ursache pruefen, dann Reset Error.",
               reason == Fault::NO_FLOW ? "Flow Error" : "Flow Data Error");
    }

    void MspaWifi::reset_fault() {
      if (!ready_ || fault_ == Fault::NONE) return;
      if (!fresh_(millis())) {
        ESP_LOGW(TAG, "Reset abgelehnt: keine aktuelle 0x08-Meldung");
        return;
      }
      // Never resume an old demand. For panel loads, require OFF before a
      // new rising edge. Periodic repeats of an old ON must not start a load.
      requested_ = {};
      apply_(true);
      panel_inhibit_.filter = true;
      panel_inhibit_.bubble = panel_inhibit_.ozone = panel_inhibit_.uvc = true;
      if (!store_fault_(Fault::NONE)) {
        store_fault_(fault_);
        return;
      }
      fault_ = Fault::NONE;
      publish_fault_();
      ESP_LOGI(TAG, "Fehler quittiert, alle Ausgaenge bleiben AUS");
    }

    void MspaWifi::check_flow_(uint32_t now) {
      if (locked()) {
        if (ready_ && now - retry_ms_ >= RETRY_OFF_MS) {
          retry_ms_ = now;
          apply_(true);
        }
        return;
      }
      if (!requested_.filter) return;
      // Use differences of unsigned times so rollover of millis() is harmless.
      // Remember gaps even if a single 00 arrives just before the deadline.
      // Missing data alone must never masquerade as two measured zeros.
      if (now - report_ms_ >= FRESH_MS && !telemetry_gap_) {
        telemetry_gap_ = true;
        ESP_LOGW(TAG, "Seit 3 s kein gueltiger Durchflussbericht. Heizung, UVC und Ozon gesperrt.");
      }
      if (now - report_ms_ >= TRIP_MS) {
        trip_(Fault::DATA);
      } else if (!flow_ok_ && now - no_flow_ms_ >= TRIP_MS) {
        trip_(telemetry_gap_ || !fresh_(now) ? Fault::DATA : Fault::NO_FLOW);
      } else if (!fresh_(now) && flow_ok_) {
        // Loss of telemetry immediately withdraws the release after FRESH_MS.
        flow_ok_ = false;
        no_flow_ms_ = report_ms_;
        apply_();
      }
    }

    void MspaWifi::flow_report_(uint8_t flags) {
      const uint32_t now = millis();
      check_flow_(now);  // A late good packet must not erase an expired deadline.
      have_report_ = true;
      report_ms_ = now;
      if (!requested_.filter || locked()) return;
      // Evaluate both bits atomically, before any forwarding to the panel.
      const bool valid_flow = (flags & 0x03u) != 0;
      if (valid_flow == flow_ok_) return;
      flow_ok_ = valid_flow;
      if (valid_flow) {
        telemetry_gap_ = false;
        ESP_LOGI(TAG, "Durchfluss gemeldet, Freigabe erteilt");
      } else {
        no_flow_ms_ = now;
        ESP_LOGW(TAG, "Beide Durchflussbits AUS. Heizung, UVC und Ozon gesperrt. Frist 15 s.");
      }
      apply_();
    }

    void MspaWifi::apply_(bool force) {
      mspa_state_t next = locked() ? mspa_state_t{} : requested_;
      if (!next.filter || !flow_ok_ || !fresh_(millis()))
        next.heater = next.ozone = next.uvc = false;

      const auto old = actual_state_;
      actual_state_ = next;
      // Always start the pump first and stop it last. During lockout, repeat
      // the entire OFF sequence, even for outputs already believed to be off.
      auto send = [this](uint8_t cmd, bool value) {
        mspa_remote_to_box_->send_output(cmd, value);
      };
      if (next.filter && (force || !old.filter)) send(CMD_SET_FILTER, true);
      if (force || next.heater != old.heater) send(CMD_SET_HEATER, next.heater);
      if (force || next.ozone != old.ozone) send(CMD_SET_OZONE, next.ozone);
      if (force || next.uvc != old.uvc) send(uvc_command_, next.uvc);
      if (force || next.bubble != old.bubble) send(CMD_SET_BUBBLE, next.bubble);
      if (!next.filter && (force || old.filter)) send(CMD_SET_FILTER, false);

      // Send every command before invoking automation callbacks.
      auto publish = [](switch_::Switch *sw, bool value) {
        if (sw && (!sw->has_state() || sw->state != value)) sw->publish_state(value);
      };
      publish(heater_switch_, actual_state_.heater);
      publish(ozone_switch_, actual_state_.ozone);
      publish(uvc_switch_, actual_state_.uvc);
      publish(bubble_switch_, actual_state_.bubble);
      publish(filter_pump_switch_, actual_state_.filter);
    }

    void MspaWifi::set_bubble(bool enabled) {
      if (locked()) return;
      requested_.bubble = enabled;
      apply_();
    }

    void MspaWifi::set_filter(bool enabled) {
      if (locked()) return;
      if (enabled && !requested_.filter) {
        // An old positive report while idle must never release the heater.
        report_ms_ = no_flow_ms_ = millis();
        ESP_LOGI(TAG, "Filterstart, warte bis zu 15 s auf Durchfluss");
        have_report_ = false;
        telemetry_gap_ = false;
        flow_ok_ = false;
      }
      if (!enabled) {
        requested_.heater = requested_.ozone = requested_.uvc = false;
        flow_ok_ = false;
      }
      requested_.filter = enabled;
      apply_();
    }

    void MspaWifi::request_water_load_(bool &load, bool enabled) {
      if (locked()) return;
      load = enabled;
      if (enabled) set_filter(true);
      else apply_();
    }

    void MspaWifi::set_heater(bool enabled) { request_water_load_(requested_.heater, enabled); }
    void MspaWifi::set_ozone(bool enabled) { request_water_load_(requested_.ozone, enabled); }
    void MspaWifi::set_uvc(bool enabled) { request_water_load_(requested_.uvc, enabled); }

    void MspaWifi::set_target_water_temperature(float target) {
      mspa_remote_to_box_->set_target_water_temperature(target);
    }

    void MspaWifi::MspaRemoteToBoxCom::send_output(uint8_t command, bool enabled) {
      uint8_t packet[MSPA_PACKET_LEN] = {MSPA_START_BYTE, command, static_cast<uint8_t>(enabled), 0};
      fill_crc(packet);
      send_packet(packet);
    }

    void MspaWifi::MspaRemoteToBoxCom::set_target_water_temperature(float target)
    {
      ESP_LOGI(TAG, "Set target temp to %f", target);
      uint8_t packet[MSPA_PACKET_LEN] = {MSPA_START_BYTE, CMD_SET_TARGET_TEMP, (uint8_t)target, 0};
      fill_crc(packet);
      send_packet(packet);
      if (mspa_->target_water_temperature_number_ != NULL) {
        mspa_->target_water_temperature_number_->publish_state(target);
      }
    }

    void MspaWifi::MspaCom::send_packet(const uint8_t *packet)
    {
      ESP_LOGD(TAG, "%s: Send packet: %02X %02X %02X %02X", name_, packet[0], packet[1], packet[2], packet[3]);

      for (int i = 0; i < MSPA_PACKET_LEN; i++)
      {
        uart_->write_byte(packet[i]);
      }
    }

    void MspaWifi::MspaBoxToRemoteCom::handle_packet(uint8_t *packet)
    {
      switch (packet[1])
      {
      case CMD_TEMP_REPORT:
      {
        float water_temperature = (float)packet[2] / 2.0f;
        ESP_LOGI(TAG, "%s: Water temp report %f", name_, water_temperature);
        if (mspa_->water_temperature_sensor_ != NULL) {
          mspa_->water_temperature_sensor_->publish_state(water_temperature);
        }
        break;
      }
      case CMD_FLOW_REPORT:
      {
        mspa_->flow_report_(packet[2]);
        bool flow_in = (packet[2] & 0x01) != 0;
        bool flow_out = (packet[2] & 0x02) != 0;
        ESP_LOGI(TAG, "%s: Flow in: %s, out: %s", name_, flow_in ? "On" : "Off", flow_out ? "On" : "Off");
        if (mspa_->flow_in_binary_sensor_ != NULL) {
          mspa_->flow_in_binary_sensor_->publish_state(flow_in);
        }
        if (mspa_->flow_out_binary_sensor_ != NULL) {
          mspa_->flow_out_binary_sensor_->publish_state(flow_out);
        }
        // Avoid sending flow on if the remote thinks that the filter pump is off
        // This avoids that the remote control ends up with "f1" error state.
        if (!mspa_->remote_state_.filter && (flow_in || flow_out)) {
          ESP_LOGI(TAG, "%s: Remote thinks filter pump is off, send no flow", name_);
          packet[2] = 0x00;
          fill_crc(packet);
        }
        break;
      }
      case CMD_TIMER_REPORT:
      {
        ESP_LOGI(TAG, "%s: Timer report: %02X", name_, packet[2]);
        break;
      }
      case 0x18:
        // Preserve the original F1 workaround for this box report.
        return;
      default:
      {
        ESP_LOGE(TAG, "%s: Unknown packet: %02X %02X %02X %02X", name_, packet[0], packet[1], packet[2], packet[3]);
        break;
      }
      }

      // Pass it through to the remote
      send_packet(packet);
    }


    void MspaWifi::MspaRemoteToBoxCom::handle_packet(uint8_t *packet) {
      mspa_->check_flow_(millis());
      // The panel periodically repeats its previous selections. Only changes
      // request a load. Use the same interlocks as the ESPHome switches.
      const bool panel_on = packet[1] == CMD_SET_BUBBLE ? packet[2] != 0 : packet[2] == 1;
      auto edge = [&](bool &old, bool &inhibit) {
        const bool changed = panel_on != old;
        old = panel_on;
        if (inhibit) {
          if (!panel_on) inhibit = false;
          return false;
        }
        return changed && !mspa_->locked();
      };
      auto &panel = mspa_->remote_state_;
      auto &inhibit = mspa_->panel_inhibit_;
      const auto &out = mspa_->actual_state_;
      const auto before = out;  // apply_ sends changed outputs itself
      bool output = false;
      switch (packet[1]) {
        case CMD_SET_TARGET_TEMP:
          if (packet[2] < 10 || packet[2] > 40) return;
          send_packet(packet);
          if (mspa_->target_water_temperature_number_)
            mspa_->target_water_temperature_number_->publish_state(packet[2]);
          return;
        case CMD_SET_HEATER:
          panel.heater = panel_on;
          output = out.heater;
          break;
        case CMD_SET_FILTER: {
          // 0x02 is a repeated state, not a button event. Compare only with
          // the previous panel value. HA commands must not change this baseline.
          if (packet[2] > 1) {
            ESP_LOGW(TAG, "Unbekannter Filterwert 0x%02X ignoriert", packet[2]);
            return;
          }
          const bool waiting_for_off = inhibit.filter;
          if (edge(panel.filter, inhibit.filter)) {
            ESP_LOGI(TAG, "Handteil Filter -> %s", panel_on ? "EIN" : "AUS");
            mspa_->set_filter(panel_on);
          } else if (waiting_for_off && !panel_on && !mspa_->locked()) {
            ESP_LOGI(TAG, "Handteil Filter bereit (AUS empfangen)");
          } else if (waiting_for_off && panel_on) {
            ESP_LOGW(TAG, "Handteil Filter wartet auf AUS. Altes EIN ignoriert.");
          }
          // set_filter already sent any changed output through the flow guard.
          if (before.filter != out.filter) return;
          output = out.filter;
          break;
        }
        case CMD_SET_BUBBLE:
          if (edge(panel.bubble, inhibit.bubble)) mspa_->set_bubble(panel_on);
          if (before.bubble != out.bubble) return;
          output = out.bubble;
          break;
        case CMD_SET_OZONE:
          if (edge(panel.ozone, inhibit.ozone)) mspa_->set_ozone(panel_on);
          if (before.ozone != out.ozone) return;
          output = out.ozone;
          break;
        case CMD_SET_UVC_ALT_1:
        case CMD_SET_UVC_ALT_2:
          if (packet[1] != uvc_command_) {
            ESP_LOGW(TAG, "Unconfigured UVC command %02X, sending OFF", packet[1]);
            send_output(packet[1], false);
            return;
          }
          if (edge(panel.uvc, inhibit.uvc)) mspa_->set_uvc(panel_on);
          if (before.uvc != out.uvc) return;
          output = out.uvc;
          break;
        default:
          if (!mspa_->locked()) send_packet(packet);
          return;
      }
      send_output(packet[1], output && !mspa_->locked());
    }

    void MspaWifi::MspaCom::loop()
    {
      if (state_ != states::WAITING_FOR_START_BYTE)
      {
        uint32_t now = millis();
        if ((now - package_start_) > MAX_PACKET_TIME_MS)
        {
          ESP_LOGE(TAG, "%s: Timeout", name_);
          state_ = states::WAITING_FOR_START_BYTE;
          bytes_received_ = 0;
        }
      }

      // Keep timeouts running even on a noisy link.
      for (int n = 0; n < 128 && uart_->available(); ++n)
      {
        uint8_t data;
        if (!uart_->read_byte(&data)) break;

        switch (state_)
        {
        case states::WAITING_FOR_START_BYTE:
          if (data != MSPA_START_BYTE)
          {
            ESP_LOGE(TAG, "%s: Bad start 0x%02X", name_, data);
            return;
          }
          state_ = states::WAITING_FOR_PACKET_END;
          packet_[0] = data;
          bytes_received_ = 1;
          package_start_ = millis();
          break;
        case states::WAITING_FOR_PACKET_END:
          packet_[bytes_received_++] = data;
          if (bytes_received_ == MSPA_PACKET_LEN)
          {
            uint8_t crc = 0;
            for (int i = 0; i < (MSPA_PACKET_LEN - 1); i++)
            {
              crc += packet_[i];
            }

            if (crc != packet_[MSPA_PACKET_LEN - 1])
            {
              ESP_LOGE(TAG, "%s: Bad CRC, got 0x%02X, expected 0x%02X", name_, packet_[MSPA_PACKET_LEN - 1], crc);
            } else {
              handle_packet(packet_);
            }

            state_ = states::WAITING_FOR_START_BYTE;
            bytes_received_ = 0;
          }
          break;
        }
      }
    }

    void MspaWifi::loop()
    {
      check_flow_(millis());
      mspa_box_to_remote_->loop();
      mspa_remote_to_box_->loop();
    }
  }
}
