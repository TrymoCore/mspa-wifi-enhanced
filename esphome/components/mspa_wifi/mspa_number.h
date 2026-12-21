#pragma once

#include "esphome/core/component.h"
#include "esphome/components/number/number.h"

#include "mspa_wifi.h"

namespace esphome
{
  namespace mspa_wifi
  {
    class MspaNumber : public number::Number, public Component
    {
    public:
      void setup() override;
      void dump_config() override;
      void control(float value) override;

      void set_mspa(MspaWifi *mspa)
      {
        mspa_ = mspa;
      }

    protected:
      MspaWifi *mspa_{nullptr};
    };

  } // namespace mspa_wifi
} // namespace esphome
