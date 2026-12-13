#pragma once

#include <modules/Module.h>

class FixedDutyModule final : public Module {
public:
    explicit FixedDutyModule(const String& name = "Fixed Duty")
        : Module(name) {}

    bool registerCapabilities() override;
    bool setup() override;
    void loop() override;
    bool deactivate() override;
};
