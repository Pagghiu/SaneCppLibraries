// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
// Parse the tiny arithmetic language and emit fresh tokens. Never splice a request into the source.
struct Expression
{
    SC::StringView input;
    char           code[1024];
    size_t         used = 0;

    SC::StringView output() const { return {{code, used}, false, SC::StringEncoding::Ascii}; }

    bool emit(SC::StringView token)
    {
        SC::StringView written;
        if (not SC::StringBuilder::formatTo({code + used, sizeof(code) - used}, written, "{} ", token))
            return false;
        used += written.sizeInBytes();
        return true;
    }

    bool take(SC::StringView token)
    {
        if (not input.startsWith(token))
            return false;
        input = input.sliceStart(token.sizeInBytes());
        return true;
    }
    void spaces() { input = input.trimStartAnyOf({' ', '\t'}); }
    bool term(unsigned depth)
    {
        spaces();
        if (depth > 12 or input.isEmpty())
            return false;
        if (take("-"))
            return emit("-") and term(depth + 1);

        auto number = input.getIterator<SC::StringIteratorASCII>();
        while (number.advanceIfMatchesRange('0', '9')) {}
        if (number.advanceIfMatches('.'))
            while (number.advanceIfMatchesRange('0', '9')) {}
        const auto literal = SC::StringView::fromIteratorFromStart(number);
        if (not literal.isEmpty())
        {
            double         value;
            char           token[48];
            SC::StringView text;
            if (literal.sizeInBytes() > 12 or not literal.parseDouble(value) or
                not SC::StringBuilder::formatTo(token, text, "{:.9e}f", value))
                return false;
            input = input.sliceStart(literal.sizeInBytes());
            take("f");
            return emit(text);
        }
        const SC::StringView functions[] = {"sin", "cos", "sqrt", "abs"};
        for (auto name : functions)
        {
            if (take(name))
            {
                take("f");
                spaces();
                return emit(name == "abs" ? SC::StringView("fabs") : name) and group(depth);
            }
        }
        if (input.startsWithAnyOf({'r', 'a', 's', 't'}))
        {
            const auto variable = input.sliceStartLength(0, 1);
            input               = input.sliceStart(1);
            return emit(variable);
        }
        return group(depth);
    }
    bool group(unsigned depth) { return take("(") and emit("(") and parse(depth + 1) and take(")") and emit(")"); }
    bool parse(unsigned depth = 0)
    {
        if (not term(depth))
            return false;
        spaces();
        while (input.startsWithAnyOf({'+', '-', '*', '/'}))
        {
            if (not emit(input.sliceStartLength(0, 1)))
                return false;
            input = input.sliceStart(1);
            if (not term(depth))
                return false;
            spaces();
        }
        return true;
    }
    bool valid() { return parse() and input.isEmpty(); }
};
