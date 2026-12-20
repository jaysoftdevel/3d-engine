// Host tool for the compatibility renderer. Only the tool links d3dcompiler.
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
    const auto hr = D3DCompileFromFile(L"render.hlsl", nullptr, nullptr, argv[1], argv[2],
        D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
        code.GetAddressOf(), errors.GetAddressOf());
    if (errors)
        std::cerr.write(static_cast<const char*>(errors->GetBufferPointer()),
            static_cast<std::streamsize>(errors->GetBufferSize()));
    if (FAILED(hr) || !code) return 1;
    std::ofstream output(argv[3], std::ios::binary);
    output.write(static_cast<const char*>(code->GetBufferPointer()),
        static_cast<std::streamsize>(code->GetBufferSize()));
    output.close();
    return output ? 0 : 1;
}
