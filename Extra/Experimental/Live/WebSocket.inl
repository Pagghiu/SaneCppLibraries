// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

// The prefix and frame stay alive until the socket finishes both writes.
struct FrameSlot
{
    SC::HttpConnection* owner = nullptr;
    char                prefix[14 + sizeof(float)];

    SC::Result send(SC::HttpConnection& client, SC::Span<char> payload, float duration)
    {
        owner        = &client;
        auto& stream = client.getWritableTransportStream();
        if (client.isWebSocketUpgraded())
        {
            SC::HttpWebSocketFrameWriter writer;
            writer.reset(SC::HttpWebSocketEndpointRole::Server);
            SC::HttpWebSocketFrameHeaderView header;
            header.opcode        = SC::HttpWebSocketOpcode::Binary;
            auto timing          = SC::Span<char>::reinterpret_object(duration);
            header.payloadLength = payload.sizeInBytes() + timing.sizeInBytes();
            SC::Span<const char> encoded;
            SC_TRY(writer.beginFrame(header, prefix, encoded));
            SC_TRY(writer.writePayload(timing));
            SC_TRY(writer.writePayload(payload));
            SC_TRY(writer.finishFrame());
            memcpy(prefix + encoded.sizeInBytes(), timing.data(), timing.sizeInBytes());
            SC_TRY(stream.write(
                SC::AsyncBufferView(SC::Span<const char>(prefix, encoded.sizeInBytes() + timing.sizeInBytes()))));
        }
        else
        {
            SC_TRY(headers(client, 200, SC::HttpContentTypeApplicationOctetStream(), payload.sizeInBytes(), duration));
        }
        SC_TRY(stream.write(SC::AsyncBufferView(payload), [this](SC::AsyncBufferView::ID) { owner = nullptr; }));
        if (not client.isWebSocketUpgraded())
            return client.response.end();
        return SC::Result(true);
    }
};

struct Stream
{
    SC::HttpWebSocketConnectionPump   pump;
    SC::HttpWebSocketMessageAssembler messages;
    char                              input[96];

    SC::Result open(SC::HttpConnection& client)
    {
        using Handshake       = SC::HttpWebSocketHandshake;
        const auto validation = Handshake::validateServerRequest(client.request);
        if (not validation.accepted())
            return Handshake::rejectServerConnection(client.response, validation);
        messages.reset(input);
        messages.onMessage = [&client](SC::HttpWebSocketOpcode opcode, SC::Span<const char> data)
        {
            return SC::Result(opcode == SC::HttpWebSocketOpcode::Text and
                              enqueueFrame(client, SC::StringView(data, false, SC::StringEncoding::Ascii)));
        };
        SC::HttpWebSocketTransportView transport{&client.getReadableTransportStream(),
                                                 &client.getWritableTransportStream(), &client.buffersPool};
        SC_TRY(pump.attach(transport, SC::HttpWebSocketEndpointRole::Server));
        pump.getEndpoint().onFrameHeader = [this](const SC::HttpWebSocketFrameHeaderView& h)
        { return messages.onFrameHeader(h); };
        pump.onDataFramePayload = [this](SC::HttpWebSocketOpcode, SC::Span<char> part, bool last)
        { return messages.onFramePayload(part, last); };
        char key[Handshake::AcceptKeyLength];
        return Handshake::acceptServerConnection(client, transport, key, SC::HttpWebSocketSha1Mode::SelfContained);
    }
};
