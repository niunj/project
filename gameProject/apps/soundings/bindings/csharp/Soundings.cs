using System;
using System.Text;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Soundings {
    public sealed class Chart : SafeHandleZeroOrMinusOneIsInvalid {
        const string Library = "soundings";
        const CallingConvention C = CallingConvention.Cdecl;
        [DllImport(Library, CallingConvention=C)] static extern uint snd_abi();
        [DllImport(Library, CallingConvention=C)] static extern IntPtr snd_create();
        [DllImport(Library, CallingConvention=C)] static extern void snd_destroy(IntPtr v);
        [DllImport(Library, CallingConvention=C)] static extern int snd_open(Chart v, byte[] data, uint len);
        [DllImport(Library, CallingConvention=C)] static extern int snd_resize(Chart v, int w, int h);
        [DllImport(Library, CallingConvention=C)] static extern void snd_fit(Chart v);
        [DllImport(Library, CallingConvention=C)] static extern void snd_pan(Chart v, double dx, double dy);
        [DllImport(Library, CallingConvention=C)] static extern void snd_zoom(Chart v, double factor, double x, double y);
        [DllImport(Library, CallingConvention=C)] static extern void snd_style(Chart v, uint layers, int night);
        [DllImport(Library, CallingConvention=C)] static extern int snd_render(Chart v, [Out] byte[] rgba, uint size);
        [DllImport(Library, CallingConvention=C)] static extern IntPtr snd_info(Chart v);
        [DllImport(Library, CallingConvention=C)] static extern IntPtr snd_pick(Chart v, double x, double y);
        [DllImport(Library, CallingConvention=C)] static extern IntPtr snd_error(Chart v);

        public Chart() : base(true) {
            if (snd_abi()!=1) throw new InvalidOperationException("Unsupported SDK version");
            SetHandle(snd_create());
            if (IsInvalid) throw new InvalidOperationException("Chart allocation failed");
        }
        protected override bool ReleaseHandle(){snd_destroy(handle);return true;}
        static string Utf8(IntPtr p) {
            int n = 0;
            while(Marshal.ReadByte(p,n)!=0) n++;
            var bytes = new byte[n];
            Marshal.Copy(p,bytes,0,n);
            return Encoding.UTF8.GetString(bytes);
        }
        void Check(int ok){if (ok==0) throw new InvalidOperationException(Utf8(snd_error(this)));}
        public void Open(byte[] bytes){Check(snd_open(this,bytes,(uint)bytes.Length));}
        public void Resize(int width,int height){Check(snd_resize(this,width,height));}
        public void Fit(){snd_fit(this);}
        public void Pan(double dx,double dy){snd_pan(this,dx,dy);}
        public void Zoom(double factor,double x,double y){snd_zoom(this,factor,x,y);}
        public void Style(uint layers,bool night){snd_style(this,layers,night?1:0);}
        public void Render(byte[] rgba){Check(snd_render(this,rgba,(uint)rgba.Length));}
        public string Info(){return Utf8(snd_info(this));}
        public string Pick(double x,double y){return Utf8(snd_pick(this,x,y));}
    }
}
