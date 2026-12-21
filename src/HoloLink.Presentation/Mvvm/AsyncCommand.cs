using System.Windows.Input;

namespace HoloLink.Presentation.Mvvm;

public sealed class AsyncCommand : ICommand
{
    private readonly Func<Task> _execute;
    private readonly Func<bool> _canExecute;
    private readonly Action<Exception> _onError;

    private bool _isExecuting;

    public AsyncCommand(
        Func<Task> execute,
        Func<bool> canExecute,
        Action<Exception> onError)
    {
        _execute = execute ?? throw new ArgumentNullException(nameof(execute));

        _canExecute = canExecute ?? throw new ArgumentNullException(nameof(canExecute));

        _onError = onError ?? throw new ArgumentNullException(nameof(onError));
    }

    public event EventHandler? CanExecuteChanged;

    public bool CanExecute(object? parameter)
    {
        // 실행 중에는 같은 명령을 다시 시작하지 않는다.
        return !_isExecuting && _canExecute();
    }

    public async void Execute(object? parameter)
    {
        if (!CanExecute(parameter))
        {
            return;
        }

        _isExecuting = true;
        NotifyCanExecuteChanged();

        try
        {
            await _execute();
        }
        catch (Exception error)
        {
            // 명령 처리 실패를 ViewModel의 오류 표시 경로로 전달한다.
            _onError(error);
        }
        finally
        {
            _isExecuting = false;
            NotifyCanExecuteChanged();
        }
    }

    public void NotifyCanExecuteChanged()
    {
        CanExecuteChanged?.Invoke(this, EventArgs.Empty);
    }
}
