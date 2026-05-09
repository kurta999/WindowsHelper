#include "pch.hpp"

constexpr uint32_t RX_QUEUE_MAX_SIZE = 1000;

constexpr auto SERIAL_PORT_TIMEOUT           = 100ms;
constexpr auto SERIAL_PORT_EXCEPTION_TIMEOUT = 1000ms;

constexpr size_t MAX_HOLDING_REG_ONCE = 120;

template <typename In> inline void WriteToByteBuffer(std::vector<uint8_t>& vec, const In& data)
{
    using T = std::decay_t<decltype(data)>;
    if constexpr(is_any<T, uint8_t, int8_t>)
    {
        vec.push_back(data);
    }
    else if constexpr(is_any<T, uint16_t, int16_t>)
    {
        vec.push_back(data >> 8 & 0xFF);
        vec.push_back(data & 0xFF);
    }
    else
        static_assert(always_false_v<T>, "bad type - WriteToByteBuffer!");
}

ModbusMasterSerialPort::ModbusMasterSerialPort() = default;

ModbusMasterSerialPort::~ModbusMasterSerialPort()
{
    std::unique_lock lock{ m_RecvMutex };
    m_RecvData.push_back(10);
    m_RecvCv.notify_all();
}

uint8_t ModbusMasterSerialPort::ExtractFunctionCode(const std::vector<uint8_t>& data) const
{
    if (!IsTcp()) return data.size() > 1 ? data[1] : 0xFF;
    return data.size() > 7 ? data[7] : 0xFF;
}

size_t ModbusMasterSerialPort::TrimmedLen(size_t raw_len) const
{
    return (IsTcp() && raw_len > 6) ? raw_len - 6 : raw_len;
}

bool ModbusMasterSerialPort::WaitForResponse()
{
    std::unique_lock lock{ m_RecvMutex };
    return m_RecvCv.wait_for(lock, *m_stopToken, std::chrono::milliseconds(m_ResponseTimeout),
        [this]() { return m_RecvData.size() > 0; });
}

ModbusMasterSerialPort::ResponseStatus ModbusMasterSerialPort::NotifyAndWaitForResponse(const std::vector<uint8_t>& vec)
{
    m_SentData = vec;
    is_notification_pending = true;

    bool cv_ret = WaitForResponse();
    ResponseStatus ret = ResponseStatus::Timeout;

    if(cv_ret)
    {
        if(IsTcp())
        {
            m_LastDataCrcOk = true;
            uint16_t length = m_RecvData[4] << 8 | m_RecvData[5] & 0xFF;
            if(length != m_RecvData.size() - 6)
                m_LastDataCrcOk = false;
        }

        if (m_recorder && m_recorder->IsRecording())
        {
            ModbusErrorType error_type = m_LastDataCrcOk ? ModbusErrorType::MB_ERR_OK : ModbusErrorType::MB_ERR_CRC;
            m_recorder->RecordFrame(MODBUS_LOG_DIR_RX, ExtractFunctionCode(m_RecvData),
                error_type, m_RecvData.data(), TrimmedLen(m_RecvData.size()));
        }

        timeout_packets = 0;
        if(!m_LastDataCrcOk)
        {
            ret = ResponseStatus::CrcError;
        }
        else
        {
            if((!IsTcp() && m_RecvData.size() == 3) || (IsTcp() && m_RecvData.size() == 9))
            {
                uint16_t err_response = !IsTcp() ? m_RecvData[1] : m_RecvData[8];
                if((err_response >= 129 && err_response <= 134) || (err_response >= 143 && err_response <= 144))
                {
                    modbusErrorCount[err_response]++;
                    ret = ResponseStatus::ModbusError;

                    if (!m_recorder || !m_recorder->IsReady()) return ret;
                    if (m_recorder->IsRecording())
                    {
                        m_recorder->RecordFrame(MODBUS_LOG_DIR_TX, ExtractFunctionCode(m_RecvData),
                            static_cast<ModbusErrorType>(err_response),
                            m_RecvData.data(), TrimmedLen(m_RecvData.size()));
                    }
                    return ret;
                }
            }
            ret = ResponseStatus::Ok;
        }
    }
    else
    {
        if (!m_recorder || !m_recorder->IsReady()) { timeout_packets++; return ret; }
        if (m_recorder->IsRecording())
        {
            uint8_t fc = m_SentData.size() > 2 ? m_SentData[1] : 0xFF;
            m_recorder->RecordFrame(MODBUS_LOG_DIR_RX, fc, ModbusErrorType::MB_ERR_TIMEOUT,
                m_SentData.data(), m_SentData.size());
        }
        timeout_packets++;
    }
    return ret;
}

void ModbusMasterSerialPort::AddCrcToFrame(std::vector<uint8_t>& vec)
{
    if (!IsTcp())
    {
        uint16_t crc = utils::crc16_modbus(vec.data(), vec.size());
        vec.push_back(crc & 0xFF);
        vec.push_back(crc >> 8 & 0xFF);
    }
}

void ModbusMasterSerialPort::SetupHeader(std::vector<uint8_t>& vec, uint8_t slave_id, uint16_t fcode, uint16_t len)
{
    if (IsTcp())
    {
        WriteToByteBuffer<uint16_t>(vec, sequence_id);
        WriteToByteBuffer<uint16_t>(vec, 0x0);
        WriteToByteBuffer<uint16_t>(vec, len + 2);
        WriteToByteBuffer<uint8_t>(vec, slave_id);
        WriteToByteBuffer<uint8_t>(vec, fcode);
        sequence_id++;
    }
    else
    {
        WriteToByteBuffer<uint16_t>(vec, slave_id);
        WriteToByteBuffer<uint16_t>(vec, fcode);
    }
}

void ModbusMasterSerialPort::DoCleanup(std::vector<uint8_t>& recv_data)
{
    if (IsTcp() && recv_data.size() > 3)
    {
        recv_data.erase(recv_data.begin(), recv_data.begin() + 3);
        recv_data.erase(recv_data.begin() + 2, recv_data.begin() + 5);
    }
}

std::expected<std::vector<uint8_t>, ModbusError> ModbusMasterSerialPort::ReadCoilStatus(uint8_t slave_id, uint16_t read_offset, uint16_t read_count)
{
    std::vector<uint8_t> vec;
    SetupHeader(vec, slave_id, FC_ReadCoilStatus, 4);
    WriteToByteBuffer(vec, read_offset);
    WriteToByteBuffer(vec, read_count);
    AddCrcToFrame(vec);

    auto response = NotifyAndWaitForResponse(vec);
    DoCleanup(m_RecvData);

    std::vector<uint8_t> ret;
    if(response == ResponseStatus::Ok && m_RecvData.size() > 3)
        std::copy(m_RecvData.begin() + 3, m_RecvData.end(), std::back_inserter(ret));
    m_RecvData.clear();
    return ret;
}

std::expected<std::vector<uint8_t>, ModbusError> ModbusMasterSerialPort::ForceSingleCoil(uint8_t slave_id, uint16_t write_offset, bool status)
{
    std::vector<uint8_t> vec;
    SetupHeader(vec, slave_id, FC_ForceSingleCoil, 6);
    WriteToByteBuffer(vec, write_offset);
    vec.push_back(status ? 0xFF : 0x0);
    vec.push_back(0x0);
    AddCrcToFrame(vec);

    auto response = NotifyAndWaitForResponse(vec);
    DoCleanup(m_RecvData);
    m_RecvData.clear();
    return vec;
}

std::expected<std::vector<uint8_t>, ModbusError> ModbusMasterSerialPort::ReadInputStatus(uint8_t slave_id, uint16_t read_offset, uint16_t read_count)
{
    std::vector<uint8_t> vec;
    SetupHeader(vec, slave_id, FC_ReadInputStatus, 4);
    WriteToByteBuffer(vec, read_offset);
    WriteToByteBuffer(vec, read_count);
    AddCrcToFrame(vec);

    auto response = NotifyAndWaitForResponse(vec);
    DoCleanup(m_RecvData);

    std::vector<uint8_t> ret;
    if(response == ResponseStatus::Ok && m_RecvData.size() > 3)
        std::copy(m_RecvData.begin() + 3, m_RecvData.end(), std::back_inserter(ret));
    m_RecvData.clear();
    return ret;
}

std::expected<std::vector<uint16_t>, ModbusError> ModbusMasterSerialPort::ReadHoldingRegister(uint8_t slave_id, uint16_t read_offset, uint16_t read_count)
{
    std::vector<uint8_t> vec;
    SetupHeader(vec, slave_id, FC_ReadHoldingRegister, 4);
    WriteToByteBuffer(vec, read_offset);
    WriteToByteBuffer(vec, read_count);
    AddCrcToFrame(vec);

    auto response = NotifyAndWaitForResponse(vec);

    std::vector<uint16_t> ret;
    if(response == ResponseStatus::Ok)
    {
        DoCleanup(m_RecvData);
        for(size_t i = 3; i + 1 < m_RecvData.size(); i += 2)
            ret.push_back(m_RecvData[i + 1] & 0xFF | m_RecvData[i] << 8);
    }
    m_RecvData.clear();
    return ret;
}

std::expected<std::vector<uint16_t>, ModbusError> ModbusMasterSerialPort::ReadHoldingRegisters(uint8_t slave_id, uint16_t read_offset, uint16_t read_count)
{
    std::vector<uint16_t> result;
    size_t remaining = read_count;
    uint16_t offset = read_offset;
    while (remaining > 0)
    {
        size_t step = std::min<size_t>(remaining, MAX_HOLDING_REG_ONCE);
        auto tmp = ReadHoldingRegister(slave_id, offset, step);
        if (!tmp.has_value() || tmp->empty()) break;

        result.insert(result.end(), tmp->begin(), tmp->end());
        offset    += step;
        remaining -= step;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return result;
}

std::expected<std::vector<uint8_t>, ModbusError> ModbusMasterSerialPort::WriteHoldingRegister(uint8_t slave_id, uint16_t write_offset, uint16_t write_count, std::vector<uint16_t> buffer)
{
    std::vector<uint8_t> vec;
    if(write_count == 1)
    {
        SetupHeader(vec, slave_id, FC_WriteSingleRegister, 4);
        vec.push_back(write_offset >> 8 & 0xFF);
        vec.push_back(write_offset & 0xFF);
        vec.push_back(buffer[0] >> 8 & 0xFF);
        vec.push_back(buffer[0] & 0xFF);
    }
    else
    {
        size_t buffer_size = buffer.size() * 2;
        SetupHeader(vec, slave_id, FC_WriteMultipleRegister, 4 + buffer_size);
        WriteToByteBuffer(vec, write_offset);
        WriteToByteBuffer(vec, write_count);
        vec.push_back(buffer_size);
        for(auto& reg : buffer) { vec.push_back(reg >> 8 & 0xFF); vec.push_back(reg & 0xFF); }
    }
    AddCrcToFrame(vec);

    auto response = NotifyAndWaitForResponse(vec);
    DoCleanup(m_RecvData);
    m_RecvData.clear();
    return vec;
}

std::expected<std::vector<uint16_t>, ModbusError> ModbusMasterSerialPort::ReadInputRegister(uint8_t slave_id, uint16_t read_offset, uint16_t read_count)
{
    std::vector<uint8_t> vec;
    SetupHeader(vec, slave_id, FC_ReadInputRegister, 4);
    WriteToByteBuffer(vec, read_offset);
    WriteToByteBuffer(vec, read_count);
    AddCrcToFrame(vec);

    auto response = NotifyAndWaitForResponse(vec);
    DoCleanup(m_RecvData);

    std::vector<uint16_t> ret;
    if(response == ResponseStatus::Ok && m_RecvData.size() > 3)
    {
        for(size_t i = 3; i + 1 < m_RecvData.size(); i += 2)
            ret.push_back(m_RecvData[i + 1] & 0xFF | m_RecvData[i] << 8);
    }
    m_RecvData.clear();
    return ret;
}

std::expected<std::vector<uint16_t>, ModbusError> ModbusMasterSerialPort::ReadInputRegisters(uint8_t slave_id, uint16_t read_offset, uint16_t read_count)
{
    std::vector<uint16_t> result;
    size_t remaining = read_count;
    uint16_t offset = read_offset;
    while(remaining > 0)
    {
        size_t step = std::min<size_t>(remaining, MAX_HOLDING_REG_ONCE);
        auto tmp = ReadInputRegister(slave_id, offset, step);
        if(!tmp.has_value() || tmp->empty()) break;

        result.insert(result.end(), tmp->begin(), tmp->end());
        offset    += step;
        remaining -= step;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return result;
}

void ModbusMasterSerialPort::Init()
{
    if(is_enabled)
    {
        auto recv_f = [this](const char* data, unsigned int len) { OnUartDataReceived(data, len); };
        auto send_f = [this](CallbackAsyncSerial& serial_port) { OnDataSent(serial_port); };
        InitInternal("ModbusMasterSerialPort", SERIAL_PORT_TIMEOUT, SERIAL_PORT_EXCEPTION_TIMEOUT, recv_f, send_f, 0, false);
    }
    else
    {
        m_worker.reset();
    }
}

void ModbusMasterSerialPort::OnUartDataReceived(const char* data, unsigned int len)
{
    if (len > 2)
    {
        if (IsTcp())
            m_RecvData.assign(data, data + len);
        else
            m_RecvData.assign(data, data + (len - 2));
    }
    else
    {
        LOG(LogLevel::Error, "RX buffer isn't empty!");
    }

    if(!m_RecvData.empty())
    {
        if (!IsTcp())
        {
            uint16_t crc = utils::crc16_modbus((void*)data, len - 2);
            m_LastDataCrcOk = (crc == (uint16_t)(data[len - 1] << 8 | data[len - 2] & 0xFF));
        }
        else
        {
            m_LastDataCrcOk = true;
        }
        m_RecvCv.notify_all();
    }
}

void ModbusMasterSerialPort::OnDataSent(CallbackAsyncSerial& serial_port)
{
    if(!m_SentData.empty())
    {
        if (m_recorder && m_recorder->IsRecording())
        {
            m_recorder->CheckMaxEntries();
            m_recorder->RecordFrame(MODBUS_LOG_DIR_TX, ExtractFunctionCode(m_SentData),
                ModbusErrorType::MB_ERR_OK, m_SentData.data(), TrimmedLen(m_SentData.size()));
        }

        serial_port.write((const char*)m_SentData.data(), m_SentData.size());
        m_LastSentData = std::move(m_SentData);
        m_SentData.clear();
    }
}
