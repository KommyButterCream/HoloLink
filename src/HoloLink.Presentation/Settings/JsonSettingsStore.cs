using System.IO;
using System.Text.Json;

namespace HoloLink.Presentation.Settings;

public sealed class JsonSettingsStore<T> where T : AppSettings, new()
{
    private static readonly JsonSerializerOptions Options = new(JsonSerializerDefaults.Web) { WriteIndented = true };
    private readonly string _path;
    private readonly string _backup;
    private bool _readOnly;
    private bool _discardBackup;

    public T Value { get; private set; } = new();
    public string? Notice { get; private set; }

    public JsonSettingsStore(string? root = null)
    {
        root ??= Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "HoloLink");
        _path = Path.Combine(root, Value.IsServer ? "Server" : "Client", "settings.json");
        _backup = _path + ".bak";

        try
        {
            Value = Read(_path) ?? Read(_backup) ?? new T();
        }
        catch (UnsupportedVersionException)
        {
            _readOnly = true;
            Notice = "지원하지 않는 설정 버전입니다. 원본을 보존하고 기본값으로 실행합니다.";
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            _readOnly = true;
            Notice = "설정을 읽지 못했습니다. 이번 실행에서는 변경 사항을 저장하지 않습니다.";
        }
    }

    private sealed class UnsupportedVersionException : Exception;

    private T? Read(string path)
    {
        try
        {
            using var stream = File.OpenRead(path);
            using var document = JsonDocument.Parse(stream);

            var root = document.RootElement;

            if (root.ValueKind != JsonValueKind.Object)
            {
                throw new JsonException();
            }

            if (root.Field("schemaVersion").ValueKind != JsonValueKind.Undefined &&
                root.Number("schemaVersion") != AppSettings.CurrentVersion)
            {
                throw new UnsupportedVersionException();
            }

            var result = new T();
            result.Load(root);

            if (path == _backup)
            {
                Notice = "백업에서 설정을 복구했습니다.";
            }

            return result;
        }
        catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException)
        {
            return null;
        }
        catch (JsonException)
        {
            Notice = "설정 파일이 손상되어 기본값을 사용합니다.";

            return null;
        }
    }

    // UI 스레드에서 호출한다. 동일 앱의 다른 인스턴스와 파일 교체 구간만 직렬화한다.
    public bool Save(bool discardBackup = false)
    {
        if (_readOnly)
        {
            return false;
        }

        // 지우기 요청이 실패한 경우 다음 저장에서도 이전 설정을 백업하지 않는다.
        _discardBackup |= discardBackup;
        string temp = _path + "." + Guid.NewGuid().ToString("N") + ".tmp";

        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
            using (var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                JsonSerializer.Serialize(stream, Value, Options);
                stream.Flush(true);
            }

            using var gate = new Mutex(false, "Local\\HoloLink.Settings." + typeof(T).Name);

            try
            {
                if (!gate.WaitOne(250))
                {
                    throw new IOException();
                }
            }
            catch (AbandonedMutexException)
            {
                // 이전 프로세스가 비정상 종료되어도 현재 스레드가 잠금을 인계받았다.
            }

            try
            {
                // 손상된 원본이나 사용자가 지운 주소가 정상 백업을 덮어쓰지 않게 한다.
                var current = Read(_path);

                if (File.Exists(_path))
                {
                    File.Replace(temp, _path, current is null || _discardBackup ? null : _backup);
                }
                else
                {
                    File.Move(temp, _path);
                }

                if (_discardBackup)
                {
                    File.Delete(_backup);
                    _discardBackup = false;
                }
            }
            finally
            {
                gate.ReleaseMutex();
            }

            Notice = null;

            return true;
        }
        catch (UnsupportedVersionException)
        {
            _readOnly = true;
            Notice = "더 새로운 설정 파일을 발견해 저장을 중단했습니다.";
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Notice = "설정을 저장하지 못했습니다. 폴더 권한과 디스크 공간을 확인해 주세요.";
        }
        finally
        {
            try
            {
                File.Delete(temp);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                System.Diagnostics.Trace.TraceWarning("임시 설정 파일을 정리하지 못했습니다.");
            }
        }

        return false;
    }
}
