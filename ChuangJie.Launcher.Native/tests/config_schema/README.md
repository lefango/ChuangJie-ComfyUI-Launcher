# Config schema fixture

这个独立 Qt Core fixture 会直接编译 Native 目录中的 schema 源码，不加载或链接 Native DLL。测试配置文件全部写入唯一的 QTemporaryDir。

在 Visual Studio x64 Developer PowerShell 中运行以下命令。请将 Qt prefix 替换为本机 Qt 6.12.1 MSVC x64 kit 路径。

    cmake -S ./ChuangJie.Launcher.Native/tests/config_schema -B ./.runtime/config-schema-fixture -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="D:/path/to/Qt/6.12.1/msvc2022_64"
    cmake --build ./.runtime/config-schema-fixture --config Release
    ctest --test-dir ./.runtime/config-schema-fixture --output-on-failure

CTest 会在测试进程启动时将 Qt Core DLL 目录加入 PATH。
