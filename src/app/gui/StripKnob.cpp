#include "StripKnob.hpp"

#include <cmath>

namespace freestudio::app {

QString stripText(core::StripParam param, double v)
{
    using P = core::StripParam;
    const auto percent = std::lround(std::abs(v) * 100);
    const auto decibels = [](double d) { return QString("%1%2 dB").arg(d >= 0 ? "+" : "").arg(d, 0, 'f', 1); };
    switch (param) {
    case P::Volume: return v <= 0.001 ? QString("−∞ dB") : decibels(static_cast<double>(core::faderDb(static_cast<float>(v))));
    case P::Gain: return decibels(v);
    case P::Filter: return percent == 0 ? QString("off") : QString("%1 %2%").arg(v < 0 ? "low-pass" : "high-pass").arg(percent);
    case P::Pan:
    case P::ReverbPan:
    case P::DelayPan: return percent == 0 ? QString("centre") : QString("%1% %2").arg(percent).arg(v < 0 ? "left" : "right");
    case P::Drive:
    case P::ReverbSend:
    case P::DelaySend: break;
    }
    return QString("%1%").arg(percent);
}

Param stripKnob(Studio& s, int insert, core::StripParam param)
{
    const auto& info = core::info(param);
    const auto target = QString("mixer/%1/%2").arg(insert).arg(info.id);
    Param p;
    p.name = info.name;
    p.value = s.stripValue(insert, param);
    p.min = static_cast<double>(info.min);
    p.max = static_cast<double>(info.max);
    p.fallback = static_cast<double>(info.fallback);
    p.set = [&s, insert, param, target](double v) {
        const auto& i = core::info(param);
        if (i.min < 0 && std::abs(v) < 0.02 * static_cast<double>(i.max))
            v = 0;   // easy to find the middle again
        s.setStripParam(insert, param, v, target);
    };
    p.text = [param](double v) { return stripText(param, v); };
    p.target = target;
    p.automate = [&s, insert, param] { s.automate(insert, param); };
    return p;
}

} // namespace freestudio::app
