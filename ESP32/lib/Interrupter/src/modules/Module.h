#pragma once

#include <Arduino.h>

class Module {
public:
    explicit Module(const String& name);
    virtual ~Module() = default;

    const String& getName() const;

    virtual bool registerCapabilities();
    virtual bool setup();
    virtual void loop();
    virtual bool deactivate();

private:
    String name;
};
