using HoloLink.Presentation;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Windows;

namespace HoloLink.Server
{
    /// <summary>
    /// 서버 영상 호스트의 생성과 종료를 연결한다.
    /// </summary>
    public partial class MainWindow : Window
    {
        private NativeVideoHost? _videoHost;
        private bool _isClosing;
        private bool _closeCompleted;
        public MainWindow()
        {
            InitializeComponent();

            Loaded += OnLoaded;
        }

        private void OnLoaded(object sender, RoutedEventArgs e)
        {
            if (DesignerProperties.GetIsInDesignMode(this))
            {
                return;
            }

            if (_videoHost is not null)
            {
                return;
            }

            var host = new NativeVideoHost();
            _videoHost = host;

            try
            {
                // 실제 부모 HWND 가 준비된 뒤 네이티브 영상 호스트 연결
                VideoContainer.Child = host;
            }
            catch (Exception error) when (
            error is COMException or
            DllNotFoundException or
            EntryPointNotFoundException or
            BadImageFormatException or
            InvalidOperationException)
            {
                // 부분 생성된 호스트도 같은 UI 스레드에서 정리한다.
                host.Dispose();

                VideoContainer.Child = null;
                _videoHost = null;

                MessageBox.Show(
                    this,
                    $"영상 창을 생성하지 못했습니다.\n\n{error.Message}",
                    "HoloLink",
                    MessageBoxButton.OK,
                    MessageBoxImage.Error);
            }
        }

        protected override async void OnClosing(CancelEventArgs e)
        {
            base.OnClosing(e);

            if (e.Cancel || _closeCompleted)
            {
                return;
            }

            e.Cancel = true;

            if (_isClosing)
            {
                return;
            }

            _isClosing = true;

            try
            {
                // 현재 Closing 호출이 반환된 뒤 종료 절차를 이어간다.
                await System.Windows.Threading.Dispatcher.Yield(
                    System.Windows.Threading.DispatcherPriority.Background);

                if (_videoHost is not null)
                {
                    await _videoHost.StopCaptureAsync();
                    _videoHost.Dispose();
                }

                VideoContainer.Child = null;
                _videoHost = null;

                _closeCompleted = true;
                Close();
            }
            catch (COMException error)
            {
                MessageBox.Show(
                    this,
                    $"영상 창을 정리하지 못했습니다.\n\n{error.Message}",
                    "HoloLink",
                    MessageBoxButton.OK,
                    MessageBoxImage.Error);
            }
            finally
            {
                _isClosing = false;
            }
        }
    }
}