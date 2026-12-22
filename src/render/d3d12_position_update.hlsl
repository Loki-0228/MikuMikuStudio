ByteAddressBuffer changes : register(t0);
RWByteAddressBuffer vertices : register(u0);
cbuffer Parameters : register(b0) { uint positions; };
[numthreads(64,1,1)]
void main(uint index : SV_DispatchThreadID) {
    // Check before loading a header. The last group can have just one
    // record, and its position data can end partway through that record.
    if (index >= positions) return;
    const uint blockSize = 32;
    uint record = (index / blockSize) * (4 + blockSize * 12);
    uint lane = index % blockSize;
    uint target = changes.Load(record) + lane;
    vertices.Store3(target * 192, changes.Load3(record + 4 + lane * 12));
}
