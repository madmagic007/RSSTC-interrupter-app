#pragma once

#include <modules/Module.h>

class RegularModule final : public Module {
public:
    explicit RegularModule(const String& name = "Regular") : Module(name) {}

    bool registerCapabilities() override;
    bool setup() override;
    void loop() override;
    bool deactivate() override;
};
