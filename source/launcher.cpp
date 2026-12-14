#include <windows.h>
#include <string>

static std::wstring PythonWindowed() {
    const wchar_t* key=L"Software\\Python\\PythonCore\\3.13\\InstallPath";
    for(HKEY root : {HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE}) {
        wchar_t value[32768]{};DWORD bytes=sizeof(value);
        if(RegGetValueW(root,key,L"WindowedExecutablePath",RRF_RT_REG_SZ,nullptr,value,&bytes)==ERROR_SUCCESS
           && GetFileAttributesW(value)!=INVALID_FILE_ATTRIBUTES)return value;
    }
    return {};
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR arguments,int) {
    wchar_t name[32768]{};
    DWORD length=GetModuleFileNameW(nullptr,name,32768);
    if(!length||length>=32768)return 1;
    std::wstring folder(name,length);folder.resize(folder.find_last_of(L"\\/"));
    auto python=folder+L"\\runtime\\pythonw.exe";
    if(GetFileAttributesW(python.c_str())==INVALID_FILE_ATTRIBUTES)python=PythonWindowed();
    if(python.empty()) {
        MessageBoxW(nullptr,L"Extract the complete portable ZIP including runtime, or install Python 3.13 x64 and Frida 17.25.1.",L"Gears + Atmos",MB_ICONERROR);
        return 1;
    }
    auto script=folder+L"\\auto_launch.py";
    if(GetFileAttributesW(script.c_str())==INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(nullptr,L"Keep this launcher with the complete extracted GearsSpatial folder.",L"Gears + Atmos",MB_ICONERROR);
        return 1;
    }
    std::wstring command=L"\""+python+L"\" -B \""+script+L"\"";
    if(arguments&&*arguments)command+=L" "+std::wstring(arguments);
    STARTUPINFOW start{};start.cb=sizeof(start);PROCESS_INFORMATION process{};
    if(!CreateProcessW(python.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,folder.c_str(),&start,&process)) {
        MessageBoxW(nullptr,L"The Gears + Atmos launcher could not start.",L"Gears + Atmos",MB_ICONERROR);
        return 1;
    }
    CloseHandle(process.hThread);
    // Stay alive while Python controls the game, so Steam can track play time.
    WaitForSingleObject(process.hProcess,INFINITE);
    DWORD code=1;GetExitCodeProcess(process.hProcess,&code);CloseHandle(process.hProcess);
    return static_cast<int>(code);
}
