#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <codecapi.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "wmcodecdspuuid.lib")
#pragma comment(lib, "ws2_32.lib")

using Microsoft::WRL::ComPtr;

void Check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        char text[16];
        sprintf_s(text, "0x%08lX", static_cast<unsigned long>(hr));
        throw std::runtime_error(std::string(operation) + " failed: " + text);
    }
}

struct Frame {
    std::vector<uint8_t> nv12;
    UINT width = 0;
    UINT height = 0;
    LONGLONG time100ns = 0;
};

class ScreenCapture {
public:
    void Initialize() {
        Check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                D3D11_SDK_VERSION, &device_, nullptr, &context_),
              "D3D11CreateDevice");

        ComPtr<IDXGIDevice> dxgiDevice;
        Check(device_.As(&dxgiDevice), "Query IDXGIDevice");
        ComPtr<IDXGIAdapter> adapter;
        Check(dxgiDevice->GetAdapter(&adapter), "Get DXGI adapter");
        ComPtr<IDXGIOutput> output;
        Check(adapter->EnumOutputs(0, &output), "Enumerate primary output");
        Check(output.As(&output1_), "Query IDXGIOutput1");

        DXGI_OUTPUT_DESC desc;
        Check(output1_->GetDesc(&desc), "Get output description");
        RecreateDuplication();
    }

    bool Capture(Frame& frame) {
        ComPtr<IDXGIResource> resource;
        DXGI_OUTDUPL_FRAME_INFO info{};
        HRESULT hr = duplication_->AcquireNextFrame(17, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) return false;
        if (hr == DXGI_ERROR_ACCESS_LOST) {
            RecreateDuplication();
            return false;
        }
        Check(hr, "AcquireNextFrame");

        ComPtr<ID3D11Texture2D> texture;
        Check(resource.As(&texture), "Query desktop texture");

        context_->CopyResource(staging_.Get(), texture.Get());

        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr = context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr)) {
            duplication_->ReleaseFrame();
            throw std::runtime_error("Could not map the desktop staging texture");
        }

        ConvertToNV12(mapped.pData, mapped.RowPitch, frame);
        context_->Unmap(staging_.Get(), 0);
        duplication_->ReleaseFrame();
        frame.time100ns = info.LastPresentTime.QuadPart;
        return true;
    }

    UINT Width() const { return width_; }
    UINT Height() const { return height_; }

private:
    static uint8_t Clamp(int value) {
        return static_cast<uint8_t>(value < 0 ? 0 : (value > 255 ? 255 : value));
    }

    void RecreateDuplication() {
        duplication_.Reset();
        Check(output1_->DuplicateOutput(device_.Get(), &duplication_), "DuplicateOutput");

        DXGI_OUTDUPL_DESC desc;
        duplication_->GetDesc(&desc);
        width_ = desc.ModeDesc.Width;
        height_ = desc.ModeDesc.Height;

        D3D11_TEXTURE2D_DESC textureDesc{};
        textureDesc.Width = width_;
        textureDesc.Height = height_;
        textureDesc.MipLevels = 1;
        textureDesc.ArraySize = 1;
        textureDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        textureDesc.SampleDesc.Count = 1;
        textureDesc.Usage = D3D11_USAGE_STAGING;
        textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Check(device_->CreateTexture2D(&textureDesc, nullptr, &staging_), "Create staging texture");
    }

    void ConvertToNV12(const void* source, UINT pitch, Frame& frame) {
        const auto* pixels = static_cast<const uint8_t*>(source);
        frame.width = width_;
        frame.height = height_;
        frame.nv12.resize(static_cast<size_t>(width_) * height_ * 3 / 2);

        uint8_t* yPlane = frame.nv12.data();
        uint8_t* uvPlane = yPlane + static_cast<size_t>(width_) * height_;

        for (UINT y = 0; y < height_; ++y) {
            const uint8_t* inputRow = pixels + static_cast<size_t>(y) * pitch;
            uint8_t* outputRow = yPlane + static_cast<size_t>(y) * width_;
            for (UINT x = 0; x < width_; ++x) {
                const uint8_t* pixel = inputRow + static_cast<size_t>(x) * 4;
                int b = pixel[0], g = pixel[1], r = pixel[2];
                outputRow[x] = Clamp(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
            }
        }

        for (UINT y = 0; y + 1 < height_; y += 2) {
            const uint8_t* row0 = pixels + static_cast<size_t>(y) * pitch;
            const uint8_t* row1 = pixels + static_cast<size_t>(y + 1) * pitch;
            uint8_t* uvRow = uvPlane + static_cast<size_t>(y / 2) * width_;
            for (UINT x = 0; x + 1 < width_; x += 2) {
                int r = 0, g = 0, b = 0;
                for (UINT dy = 0; dy < 2; ++dy) {
                    const uint8_t* row = dy == 0 ? row0 : row1;
                    for (UINT dx = 0; dx < 2; ++dx) {
                        const uint8_t* pixel = row + static_cast<size_t>(x + dx) * 4;
                        b += pixel[0]; g += pixel[1]; r += pixel[2];
                    }
                }
                r /= 4; g /= 4; b /= 4;
                uvRow[x] = Clamp(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
                uvRow[x + 1] = Clamp(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
            }
        }
    }

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutput1> output1_;
    ComPtr<IDXGIOutputDuplication> duplication_;
    ComPtr<ID3D11Texture2D> staging_;
    UINT width_ = 0;
    UINT height_ = 0;
};

class H264Encoder {
public:
    H264Encoder(UINT width, UINT height) { Initialize(width, height); }

    bool Encode(const Frame& frame, std::vector<uint8_t>& output) {
        ComPtr<IMFSample> inputSample;
        Check(MFCreateSample(&inputSample), "MFCreateSample");

        ComPtr<IMFMediaBuffer> inputBuffer;
        DWORD length = static_cast<DWORD>(frame.nv12.size());
        Check(MFCreateMemoryBuffer(length, &inputBuffer), "MFCreateMemoryBuffer");
        BYTE* destination = nullptr;
        Check(inputBuffer->Lock(&destination, nullptr, nullptr), "Lock input buffer");
        memcpy(destination, frame.nv12.data(), frame.nv12.size());
        Check(inputBuffer->Unlock(), "Unlock input buffer");
        Check(inputBuffer->SetCurrentLength(length), "Set input length");
        Check(inputSample->AddBuffer(inputBuffer.Get()), "Add input buffer");
        Check(inputSample->SetSampleTime(frame.time100ns), "Set sample time");
        Check(inputSample->SetSampleDuration(10000000 / 60), "Set sample duration");
        Check(encoder_->ProcessInput(0, inputSample.Get(), 0), "ProcessInput");

        output.clear();
        for (;;) {
            MFT_OUTPUT_DATA_BUFFER buffer{};
            DWORD status = 0;
            HRESULT hr = encoder_->ProcessOutput(0, 1, &buffer, &status);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) break;
            Check(hr, "ProcessOutput");
            if (!buffer.pSample) break;

            ComPtr<IMFMediaBuffer> outputBuffer;
            Check(buffer.pSample->ConvertToContiguousBuffer(&outputBuffer), "Convert output buffer");
            DWORD outputLength = 0;
            BYTE* bytes = nullptr;
            Check(outputBuffer->GetCurrentLength(&outputLength), "Get output length");
            Check(outputBuffer->Lock(&bytes, nullptr, &outputLength), "Lock output buffer");

            std::vector<uint8_t> avc(outputLength);
            memcpy(avc.data(), bytes, outputLength);
            outputBuffer->Unlock();

            ConvertToAnnexB(avc, output);
            buffer.pSample->Release();
            if (buffer.pEvents) buffer.pEvents->Release();
        }
        return !output.empty();
    }

private:
    void Initialize(UINT width, UINT height) {
        MFT_REGISTER_TYPE_INFO inputType{MFMediaType_Video, MFVideoFormat_NV12};
        MFT_REGISTER_TYPE_INFO outputType{MFMediaType_Video, MFVideoFormat_H264};
        IMFActivate** activates = nullptr;
        UINT32 count = 0;

        HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                               MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
                               &inputType, &outputType, &activates, &count);
        if (FAILED(hr) || count == 0) {
            hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_SORTANDFILTER,
                           &inputType, &outputType, &activates, &count);
        }
        Check(hr, "Enumerate H264 encoders");
        if (count == 0) throw std::runtime_error("No H264 encoder was found");

        Check(activates[0]->ActivateObject(IID_PPV_ARGS(&encoder_), ), "Activate H264 encoder");
        for (UINT32 i = 0; i < count; ++i) activates[i]->Release();
        CoTaskMemFree(activates);

        ComPtr<IMFMediaType> input;
        Check(MFCreateMediaType(&input), "Create input media type");
        input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(input.Get(), MF_MT_FRAME_RATE, 60, 1);
        input->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        Check(encoder_->SetInputType(0, input.Get(), 0), "Set H264 input type");

        ComPtr<IMFMediaType> output;
        Check(MFCreateMediaType(&output), "Create output media type");
        output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        MFSetAttributeSize(output.Get(), MF_MT_FRAME_SIZE, width, height);
        MFSetAttributeRatio(output.Get(), MF_MT_FRAME_RATE, 60, 1);
        output->SetUINT32(MF_MT_AVG_BITRATE, 12 * 1000 * 1000);
        output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        output->SetUINT32(MF_MT_AVC_NAL_LENGTHSIZE, 4);
        Check(encoder_->SetOutputType(0, output.Get(), 0), "Set H264 output type");

        ComPtr<ICodecAPI> codecApi;
        Check(encoder_.As(&codecApi), "Query ICodecAPI");
        VARIANT enabled{};
        enabled.vt = VT_BOOL;
        enabled.boolVal = VARIANT_TRUE;
        codecApi->SetValue(&CODECAPI_AVLowLatencyMode, &enabled);

        VARIANT zero{};
        zero.vt = VT_UI4;
        zero.uintVal = 0;
        codecApi->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &zero);

        Check(encoder_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0), "Flush encoder");
        Check(encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0), "Begin streaming");
        Check(encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0), "Start stream");
    }

    static void ConvertToAnnexB(const std::vector<uint8_t>& source, std::vector<uint8_t>& destination) {
        if (source.size() >= 4 && source[0] == 0 && source[1] == 0 &&
            ((source[2] == 1) || (source[2] == 0 && source[3] == 1))) {
            destination.insert(destination.end(), source.begin(), source.end());
            return;
        }

        size_t offset = 0;
        while (offset + 4 <= source.size()) {
            uint32_t nalLength = (static_cast<uint32_t>(source[offset]) << 24) |
                                 (static_cast<uint32_t>(source[offset + 1]) << 16) |
                                 (static_cast<uint32_t>(source[offset + 2]) << 8) |
                                 static_cast<uint32_t>(source[offset + 3]);
            offset += 4;
            if (nalLength == 0 || nalLength > source.size() - offset) break;
            destination.push_back(0); destination.push_back(0);
            destination.push_back(0); destination.push_back(1);
            destination.insert(destination.end(), source.begin() + offset,
                               source.begin() + offset + nalLength);
            offset += nalLength;
        }
    }

    ComPtr<IMFTransform> encoder_;
};

class TcpServer {
public:
    explicit TcpServer(uint16_t port) {
        WSADATA wsa{};
        Check(WSAStartup(MAKEWORD(2, 2), &wsa), "WSAStartup");
        listenSocket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSocket_ == INVALID_SOCKET) throw std::runtime_error("Could not create socket");

        BOOL noDelay = TRUE;
        setsockopt(listenSocket_, IPPROTO_TCP, TCP_NODELAY,
                   reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        InetPtonA(AF_INET, "127.0.0.1", &address.sin_addr);
        if (bind(listenSocket_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR)
            throw std::runtime_error("Could not bind 127.0.0.1:8080");
        if (listen(listenSocket_, SOMAXCONN) == SOCKET_ERROR)
            throw std::runtime_error("Could not listen on port 8080");
    }

    ~TcpServer() {
        if (clientSocket_ != INVALID_SOCKET) closesocket(clientSocket_);
        if (listenSocket_ != INVALID_SOCKET) closesocket(listenSocket_);
        WSACleanup();
    }

    void Accept() {
        if (clientSocket_ != INVALID_SOCKET) {
            char probe = 0;
            int result = recv(clientSocket_, &probe, 1, MSG_PEEK);
            if (result == 0) {
                closesocket(clientSocket_);
                clientSocket_ = INVALID_SOCKET;
            }
        }
        if (clientSocket_ != INVALID_SOCKET) return;

        SOCKET socket = accept(listenSocket_, nullptr, nullptr);
        if (socket == INVALID_SOCKET) return;

        BOOL noDelay = TRUE;
        setsockopt(socket, IPPROTO_TCP, TCP_NODELAY,
                   reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
        clientSocket_ = socket;
    }

    bool Send(const std::vector<uint8_t>& payload) {
        if (clientSocket_ == INVALID_SOCKET) return false;
        uint8_t header[4] = {
            static_cast<uint8_t>((payload.size() >> 24) & 0xff),
            static_cast<uint8_t>((payload.size() >> 16) & 0xff),
            static_cast<uint8_t>((payload.size() >> 8) & 0xff),
            static_cast<uint8_t>(payload.size() & 0xff)
        };
        if (!SendAll(header, sizeof(header))) return false;
        return SendAll(payload.data(), static_cast<int>(payload.size()));
    }

private:
    bool SendAll(const uint8_t* data, int size) {
        int sent = 0;
        while (sent < size) {
            int result = send(clientSocket_, reinterpret_cast<const char*>(data + sent), size - sent, 0);
            if (result == SOCKET_ERROR) {
                closesocket(clientSocket_);
                clientSocket_ = INVALID_SOCKET;
                return false;
            }
            sent += result;
        }
        return true;
    }

    SOCKET listenSocket_ = INVALID_SOCKET;
    SOCKET clientSocket_ = INVALID_SOCKET;
};

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    try {
        Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitializeEx");
        Check(MFStartup(MF_VERSION, MFSTARTUP_FULL), "MFStartup");

        ScreenCapture capture;
        capture.Initialize();
        H264Encoder encoder(capture.Width(), capture.Height());
        TcpServer server(8080);

        for (;;) {
            server.Accept();
            Frame frame;
            if (!capture.Capture(frame)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }

            std::vector<uint8_t> annexB;
            if (encoder.Encode(frame, annexB)) server.Send(annexB);
        }
    } catch (const std::exception& error) {
        MessageBoxA(nullptr, error.what(), "DeskLink Server Error", MB_OK | MB_ICONERROR);
        MFShutdown();
        CoUninitialize();
        return 1;
    }
}
