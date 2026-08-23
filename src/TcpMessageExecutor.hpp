#pragma once

#include "ITcpMessageExecutor.hpp"
#include "TcpMessageParser.hpp"

class IMeasurementSink;

class TcpMessageExecutor : public ITcpMessageExecutor
{
public:
    // !\brief Where a sensor broadcast arriving over TCP is handed on.
    //
    // IMeasurementSink was added to take a Sensors::Get() out of the macro
    // engine, and Sensors has implemented it since. This was the last caller
    // still going to the singleton for the same operation.
    explicit TcpMessageExecutor(IMeasurementSink& measurements);
    virtual ~TcpMessageExecutor() = default;

    TcpMessageReturn Process(const SharedSession& session, std::span<char> message) override;

private:
    IMeasurementSink& m_Measurements;

    TcpMessageReturn HandleAirQualityData(const SharedSession& session,
                                          std::span<const char> message);
    TcpMessageReturn HandleOpenExplorer(std::string_view path);
    TcpMessageReturn HandleGraphs(std::string_view file_on_disk);
};
