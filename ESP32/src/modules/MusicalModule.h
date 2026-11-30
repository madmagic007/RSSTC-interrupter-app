#pragma once

#include <modules/Module.h>

class MusicalModule final : public Module {
public:
    explicit MusicalModule(const String& name = "Musical") : Module(name) {}

    bool registerCapabilities() override;
    bool setup() override;
    void loop() override;
    bool deactivate() override;
};
