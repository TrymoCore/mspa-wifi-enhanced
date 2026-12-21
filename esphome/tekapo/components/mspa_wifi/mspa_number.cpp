#include "esphome/core/component.h"
#include "esphome/core/log.h"
#include "mspa_number.h"
#include <cmath>

namespace esphome
{
    namespace mspa_wifi
    {
        static const char *TAG = "mspa.number";

        void MspaNumber::setup()
        {
        }

        void MspaNumber::control(float value)
        {
            if (mspa_ == nullptr)
            {
                ESP_LOGI(TAG, "mspa_ was not set");
                return;
            }
            if (!std::isfinite(value) || value < this->traits.get_min_value() ||
                value > this->traits.get_max_value() || value != std::floor(value))
            {
                ESP_LOGW(TAG, "Invalid target temperature: %f", value);
                return;
            }
            ESP_LOGI(TAG, "New target temp from HA: %f", value);
            mspa_->set_target_water_temperature(value);
        }

        void MspaNumber::dump_config()
        {
            ESP_LOGCONFIG(TAG, "MSpa target temperature");
        }

    } // namespace mspa_wifi
} // namespace esphome
