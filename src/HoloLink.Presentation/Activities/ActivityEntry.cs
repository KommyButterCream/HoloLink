namespace HoloLink.Presentation.Activities;

public enum ActivitySeverity
{
    Information,
    Success,
    Warning,
    Error
}

public sealed record ActivityEntry(
    DateTimeOffset Timestamp,
    ActivitySeverity Severity,
    string Message,
    string? Detail)
{
    public string Time => Timestamp.LocalDateTime.ToString("HH:mm:ss");

    public string FullTime => Timestamp.LocalDateTime.ToString("yyyy-MM-dd HH:mm:ss");
    public DateTime Date => Timestamp.LocalDateTime.Date;
}
