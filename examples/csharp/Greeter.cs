namespace Greetings;

public static class Greeter
{
    public static string Welcome(string name)
    {
        var recipient = name;
        return Formatter.Format(recipient: recipient);
    }
}
