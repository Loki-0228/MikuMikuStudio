// Included by mf_h264_startup_tests.cpp. The four quadrants are intentionally
// asymmetric so both row order and UV order are observable at the writer.
std::vector<unsigned char> BottomUpQuadrants(int width,int height) {
    const unsigned char colors[4][4]={{0,0,255,255},{0,255,0,255},{255,0,0,255},{255,255,255,255}};
    std::vector<unsigned char> pixels(std::size_t(width)*height*4);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){
        const auto* color=colors[(y>=height/2?2:0)+(x>=width/2?1:0)];
        std::memcpy(pixels.data()+(std::size_t(height-1-y)*width+x)*4,color,4);
    }
    return pixels;
}
std::vector<unsigned char> MappedBgra(const std::vector<unsigned char>& packed, int width,
                                      int height, std::size_t pitch) {
    // No padding after the last row, as with GetCopyableFootprints.
    std::vector<unsigned char> mapped(pitch * (height - 1) + width * 4, 0xA7);
    for (int y = 0; y < height; ++y)
        std::memcpy(mapped.data() + y * pitch, packed.data() + (height - 1 - y) * width * 4, width * 4);
    return mapped;
}
void CheckOddH264Padding() {
    std::uint32_t seed = 0x23456789u;
    for (int height : {1, 5, 6}) for (int width : {1, 7, 8, 9, 14, 15, 16, 17, 63, 64}) {
        const int codedWidth = CodedExtent(width), codedHeight = CodedExtent(height);
        std::vector<unsigned char> source(width * height * 4);
        for (auto& byte : source) {
            seed = seed * 1664525u + 1013904223u;
            byte = static_cast<unsigned char>(seed >> 24);
        }
        const std::size_t pitch = width * 4 + 13;
        const auto mapped = MappedBgra(source, width, height, pitch);
        std::vector<unsigned char> expected(codedWidth * codedHeight * 4), rgb(expected.size());
        for (int y = 0; y < codedHeight; ++y) for (int x = 0; x < codedWidth; ++x) {
            const auto* pixel = source.data() + ((height - 1 - std::min(y, height - 1)) * width + std::min(x, width - 1)) * 4;
            std::memcpy(expected.data() + ((codedHeight - 1 - y) * codedWidth + x) * 4, pixel, 4);
        }
        CopyPaddedBgra(source.data(), width, height, rgb.data());
        Check(rgb == expected, "RGB32 pads right and bottom edges without scaling, cropping or flipping");
        std::fill(rgb.begin(), rgb.end(), static_cast<unsigned char>(0));
        CopyPaddedBgra(mapped.data(), width, height, rgb.data(), pitch);
        Check(rgb == expected, "top-down mapped RGB32 ignores row padding and writes a bottom-up sample");
        std::vector<unsigned char> nv12(codedWidth * codedHeight * 3 / 2), control(nv12.size());
        ConvertBgraToNv12(source.data(), width, height, nv12.data());
        // Use scalar 2x2 tiles to check vector blocks, tails and edge extension.
        for (int y = 0; y < codedHeight; y += 2) for (int x = 0; x < codedWidth; x += 2) {
            const auto* top = expected.data() + ((codedHeight - y - 1) * codedWidth + x) * 4;
            unsigned char tile[16], output[6];
            std::memcpy(tile, top - codedWidth * 4, 8);
            std::memcpy(tile + 8, top, 8);
            ConvertBgraToNv12(tile, 2, 2, output);
            std::memcpy(control.data() + y * codedWidth + x, output, 2);
            std::memcpy(control.data() + (y + 1) * codedWidth + x, output + 2, 2);
            std::memcpy(control.data() + (codedHeight + y / 2) * codedWidth + x, output + 4, 2);
        }
        Check(nv12 == control, "NV12 odd-source conversion matches the edge-extended reference");
        std::fill(nv12.begin(), nv12.end(), static_cast<unsigned char>(0));
        ConvertBgraToNv12(mapped.data(), width, height, nv12.data(), pitch);
        Check(nv12 == control, "mapped NV12 conversion exactly matches scalar 2x2 tiles");
    }
}
void H264InputOrientation() {
    constexpr int width=8,height=8;
    const auto pixels=BottomUpQuadrants(width,height);
    for(bool nv12:{true,false}){
        captureFrame=true;capturedFrame.clear();capturedStride=0;
        DWORD stream=0;
        Check(SUCCEEDED(AddH264VideoStream(&writers[0],width,height,30,1000000,nv12,&stream)),"negotiate production encoder input");
        Check(capturedStride==(nv12?width:-width*4),"NV12 is top-down and software RGB32 remains bottom-up");
        DShowRecorder recorder{};auto recording=std::make_unique<Recording>();
        recording->writer=&writers[0];recording->videoStream=stream;recording->width=width;recording->height=height;
        recording->nv12Input=nv12;recording->frameBytes=pixels.size();recording->frameDuration=333333;
        gRecordings.emplace(&recorder,std::move(recording));
        Check(WriteBuiltInH264Frame(&recorder,pixels.data(),pixels.size()),"submit real production frame conversion");
        if(nv12){
            Check(capturedFrame.size()==width*height*3/2,"NV12 sample retains exact dimensions");
            const auto y=[&](int x,int row){return capturedFrame[std::size_t(row)*width+x];};
            Check(y(0,0)==62&&y(width-1,0)==172&&y(0,height-1)==32&&y(width-1,height-1)==234,
                "NV12 luma keeps red/green on top and blue/white on the bottom");
            const auto uv=[&](int x,int row,int component){return capturedFrame[width*height+std::size_t(row)*width+x+component];};
            Check(uv(0,0,0)==102&&uv(0,0,1)==240&&uv(width-2,0,0)==41&&uv(width-2,0,1)==26&&
                uv(0,height/2-1,0)==239&&uv(0,height/2-1,1)==117&&uv(width-2,height/2-1,0)==128&&uv(width-2,height/2-1,1)==128,
                "NV12 chroma follows the same vertical direction without swapping U and V");
        }else Check(capturedFrame==pixels,"software RGB32 bytes are unchanged");
        const auto expected = capturedFrame;
        constexpr std::size_t pitch = 256;
        const auto mapped = MappedBgra(pixels, width, height, pitch);
        capturedFrame.clear();
        Check(WriteBuiltInH264FrameTopDown(&recorder, mapped.data(), pitch, mapped.size()) &&
              capturedFrame == expected && gRecordings.at(&recorder)->frameIndex == 2,
              "mapped input reaches the same encoder format and advances the frame count once");
        const auto writes = frameWrites;
        Check(!WriteBuiltInH264FrameTopDown(&recorder, mapped.data(), nv12 ? pitch : width * 4 - 1,
                                            mapped.size() - 1) && frameWrites == writes,
              "reject truncated mapped rows or a short pitch before writing a sample");
        std::int32_t failure = 0;
        Check(!FinishBuiltInH264Recording(&recorder, 2, &failure) && failure == E_INVALIDARG,
              "a malformed mapping fails finalization even after the expected number of frames");
        captureFrame=false;
    }
}
void H264EncodedOrientation(const std::filesystem::path& root, bool odd = false) {
    std::filesystem::create_directories(root);
    constexpr int width=128,height=96;
    const int renderWidth = odd ? width - 1 : width;
    const int renderHeight = odd ? height - 1 : height;
    const auto pixels=BottomUpQuadrants(renderWidth,renderHeight);
    constexpr std::size_t pitch = width * 4;
    const auto mapped = MappedBgra(pixels, renderWidth, renderHeight, pitch);
    for(bool nv12:{false,true}){
        const auto path=root/(nv12?L"nv12-input.mp4":L"rgb32-input.mp4");
        Check(!std::filesystem::exists(path),"encode only fresh owned output files");
        const auto oldOutput = std::string("previous video bytes");
        if (!nv12) {
            std::ofstream old(path, std::ios::binary);
            old << oldOutput;
            Check(old.good(), "create an owned prior video for the real replacement");
        }
        DShowRecorder recorder{};
        const auto encode = [&] {
            auto recording=std::make_unique<Recording>();
            recording->width=renderWidth;recording->height=renderHeight;recording->frameBytes=pixels.size();
            recording->frameDuration=333333;recording->nv12Input=nv12;
            // Use software encoding for both the RGB32 and NV12 input paths.
            Check(SUCCEEDED(PrepareRecordingOutput(*recording,path.c_str(),nullptr,nullptr)), "reserve a real temporary MP4");
            Check(SUCCEEDED(OpenH264SinkWriterGuarded(&recording->writer,recording->temporary.c_str(),false,width,height,
                30,1000000,nv12,&recording->videoStream)),"create real MP4 encoder with RGB32 or NV12 input");
            Check(SUCCEEDED(recording->writer->BeginWriting()),"start real orientation encoding");
            gRecordings.emplace(&recorder,std::move(recording));
            for (int frame = 0; frame < 3; ++frame)
                Check(odd ? WriteBuiltInH264FrameTopDown(&recorder, mapped.data(), pitch, mapped.size())
                          : WriteBuiltInH264Frame(&recorder, pixels.data(), pixels.size()),
                      "encode asymmetric colour frame");
        };
        encode();
        if (!nv12) {
            const auto read = [&] {
                std::ifstream file(path, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(file), {});
            };
            Check(read() == oldOutput, "the previous output remains readable during real encoding");
            const auto changed = oldOutput + " edited while encoding";
            { std::ofstream file(path, std::ios::binary | std::ios::trunc); file << changed; Check(file.good(), "change the existing file before finalization"); }
            std::int32_t failure = 0;
            Check(!FinishBuiltInH264Recording(&recorder, 3, &failure) &&
                  failure == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) && read() == changed &&
                  std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator()) == 1,
                  "real MP4 publication preserves the edited destination and retires the temporary output");
            encode();
            std::puts("PASS real H264 refuses changed destination and restarts at the same path");
        }
        Check(FinishBuiltInH264Recording(&recorder,3),"finalize real orientation MP4");

        IMFAttributes* attributes=nullptr;IMFSourceReader* reader=nullptr;
        Check(SUCCEEDED(MFCreateAttributes(&attributes,2)),"create decoder attributes");
        attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,TRUE);
        attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,FALSE);
        Check(SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(),attributes,&reader)),"decode encoded MP4");attributes->Release();
        reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS,FALSE);
        reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM,TRUE);
        IMFMediaType* type=nullptr;Check(SUCCEEDED(MFCreateMediaType(&type)),"create NV12 decode request");
        type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);type->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12);
        Check(SUCCEEDED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,nullptr,type)),"request top-down NV12 decoded pixels");type->Release();
        IMFMediaType* actual=nullptr;Check(SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,&actual)),"read decoded geometry");
        UINT32 decodedWidth=0,decodedHeight=0,stride=width;
        Check(SUCCEEDED(MFGetAttributeSize(actual,MF_MT_FRAME_SIZE,&decodedWidth,&decodedHeight))&&decodedWidth==width&&decodedHeight==height,"decoded dimensions match the source");
        actual->GetUINT32(MF_MT_DEFAULT_STRIDE,&stride);actual->Release();
        Check(stride>=width&&stride<width*4,"decoded NV12 has a positive luma stride");
        IMFSample* sample=nullptr;
        for(int attempt=0;attempt<20&&!sample;++attempt){DWORD flags=0;LONGLONG time=0;
            Check(SUCCEEDED(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,0,nullptr,&flags,&time,&sample)),"read encoded first frame");
            Check(!(flags&(MF_SOURCE_READERF_ERROR|MF_SOURCE_READERF_ENDOFSTREAM)),"first frame decodes before end of stream");
        }
        Check(sample!=nullptr,"decoded first frame is present");
        IMFMediaBuffer* buffer=nullptr;Check(SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)),"read decoded frame buffer");
        BYTE* data=nullptr;DWORD size=0;Check(SUCCEEDED(buffer->Lock(&data,nullptr,&size)),"lock decoded frame");
        Check(size>=std::size_t(stride)*height*3/2,"decoded buffer contains both planes");
        const auto y=[&](int x,int row){return int(data[std::size_t(row)*stride+x]);};
        Check(y(width/4,height/4)>y(width/4,3*height/4)+15&&y(3*width/4,3*height/4)>y(3*width/4,height/4)+25,
            "decoded MP4 retains the vertical brightness pattern");
        const auto uv=[&](int x,int row,int component){return int(data[std::size_t(stride)*height+std::size_t(row/2)*stride+(x&~1)+component]);};
        Check(uv(width/4,height/4,1)>uv(width/4,height/4,0)+50&&
            uv(width/4,3*height/4,0)>uv(width/4,3*height/4,1)+50&&
            uv(3*width/4,height/4,0)<110&&uv(3*width/4,height/4,1)<110&&
            std::abs(uv(3*width/4,3*height/4,0)-128)<15&&std::abs(uv(3*width/4,3*height/4,1)-128)<15,
            "decoded MP4 keeps red/green above blue/white without mirroring or colour-plane inversion");
        buffer->Unlock();buffer->Release();sample->Release();reader->Release();
        std::printf("PASS decoded orientation input=%s file=%ls\n",nv12?"NV12":"RGB32",path.c_str());
    }
}
