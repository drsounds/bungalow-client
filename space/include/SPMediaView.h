#ifndef SP_MEDIA_VIEW_H
#define SP_MEDIA_VIEW_H

namespace space {
    /// A native view showing what is playing, such as a video. The UI only
    /// places it; see SPMediaSurfaceElement.
    class SPMediaView {
    public:
        virtual ~SPMediaView() = default;
        /// Window-relative bounds in pixels.
        virtual void setBounds(int x, int y, int width, int height) = 0;
        virtual void setVisible(bool visible) = 0;
    };
}

#endif
