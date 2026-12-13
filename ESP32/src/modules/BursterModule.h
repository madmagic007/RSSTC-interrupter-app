#pragma once

#include <modules/Module.h>

class BursterModule final : public Module {
public:
    explicit BursterModule(const String& name = "Burster")
        : Module(name) {}

    bool registerCapabilities() override;
    bool setup() override;
    void loop() override;
    bool deactivate() override;
};
