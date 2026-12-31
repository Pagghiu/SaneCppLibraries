// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "plugin/plugin.h"

namespace Ftl::Plugins::Wire
{
void derive(const Plugin::DeriveIn& in, Plugin::Out& out)
{
    const auto& d = in.decl;
    Vec<String> keys;
    String      schema    = "[";
    String      checks    = "true";
    bool        seen[256] = {};
    String code = "template<> struct SC::Reflection::Reflect<" + d.qualified + "> : SC::Reflection::ReflectStruct<" +
                  d.qualified +
                  "> { template<class Visitor> static constexpr bool visit(Visitor&& builder) { return true";
    for (const auto& field : d.fields)
    {
        String key(field.name);
        int    id = -1;
        String bounds;
        String name(field.name);
        for (const auto& attr : field.attrs)
        {
            if (attr.ns == "wire" and attr.name == "range")
            {
                if (not bounds.empty() or attr.args.size() != 2 or attr.args[0].kind != Plugin::Value::Kind::Int or
                    attr.args[1].kind != Plugin::Value::Kind::Int or attr.args[0].i > attr.args[1].i)
                    return out.error(attr.pos, "expected wire range(min, max)");
                auto lo = std::to_string(attr.args[0].i);
                auto hi = std::to_string(attr.args[1].i);
                bounds  = ",\"min\":" + lo + ",\"max\":" + hi;
                checks += " && v." + name + " >= " + lo + " && v." + name + " <= " + hi;
                continue;
            }
            if (attr.ns != "wire" or attr.name != "id")
                continue;
            if (id >= 0 or attr.args.empty() or attr.args.size() > 2 or attr.args[0].kind != Plugin::Value::Kind::Int or
                attr.args[0].i < 0 or attr.args[0].i > 255)
                return out.error(attr.pos, "expected one wire id in 0..255");
            id = int(attr.args[0].i);
            if (attr.args.size() == 2)
            {
                key = attr.args[1].s;
                if (attr.args[1].kind != Plugin::Value::Kind::String or key.empty() or
                    key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") !=
                        String::npos)
                    return out.error(attr.pos, "expected a stable ASCII field name");
            }
        }
        if (id < 0)
            return out.error(field.pos, "missing stable wire id");
        // The SVG editor exposes additional numeric Control fields as sliders.
        if ((d.qualified == "Control" or d.qualified == "Vec2") and key != "label" and key != "position" and
            (bounds.empty() or not field.type or
             not field.type->is(key == "scale" ? Plugin::Type::Kind::Float : Plugin::Type::Kind::Int) or
             field.type->size != 4 or (key != "scale" and field.type->is_unsigned)))
            return out.error(field.pos, "use an int with wire::range(min, max) for inspector fields");
        if (d.qualified == "Control" and key == "position")
            checks += " && valid(v.position)";
        if (seen[id])
            return out.error(field.pos, "duplicate wire id " + std::to_string(id));
        seen[id] = true;
        for (const auto& other : keys)
            if (key == other)
                return out.error(field.pos, "duplicate JSON key " + key);
        keys.push_back(key);
        if (schema != "[")
            schema += ",";
        schema += "{\"key\":\"" + key + "\",\"tag\":" + std::to_string(id) + bounds + "}";
        code += " && builder(" + std::to_string(id) + ", &T::" + name + ", \"" + key + "\", " +
                std::to_string(field.offset) + ")";
    }
    code += "; } };";
    code += "static constexpr char " + d.qualified + "Schema[] = R\"(" + schema + "])\";";
    code += "static bool valid(const " + d.qualified + "& v) { return " + checks + "; }";
    out.code(code, 0);
}
} // namespace Ftl::Plugins::Wire
FTLC_PLUGIN(
    {.name = "wire", .derives = {"record"}, .derive = Ftl::Plugins::Wire::derive, .attributes = {"id", "range"}});
