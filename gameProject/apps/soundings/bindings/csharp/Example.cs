using System;
using System.IO;
using Soundings;
class Example {
    static void Main(string[] args) {
        using (var chart = new Chart()) {
            chart.Resize(960,640);
            if (args.Length>0) chart.Open(File.ReadAllBytes(args[0]));
            chart.Fit();
            byte[] frame = new byte[960*640*4];
            chart.Render(frame);
            Console.WriteLine(chart.Info());
            Console.WriteLine(chart.Pick(480,320));
            if (args.Length>1) File.WriteAllBytes(args[1],frame);
        }
    }
}
