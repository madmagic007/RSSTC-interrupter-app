#pragma once

#include <modules/Module.h>

class LongPulsesModule final : public Module {
public:
    explicit LongPulsesModule(const String& name = "Long pulses")
        : Module(name) {}

    bool registerCapabilities() override;
    bool setup() override;
    void loop() override;
    bool deactivate() override;
};
