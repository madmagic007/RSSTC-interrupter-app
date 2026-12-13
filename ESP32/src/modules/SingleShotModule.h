#pragma once

#include <modules/Module.h>

class SingleShotModule final : public Module {
public:
    explicit SingleShotModule(const String& name = "Single Shot")
        : Module(name) {}

    bool registerCapabilities() override;
    bool setup() override;
    void loop() override;
    bool deactivate() override;
};
