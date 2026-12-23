#include "earth_archive_roam.h"
#include "../viewport3d/QtVoxelSurface.h"
#include <vsgraysim/render/SharedViewport.h>
#include <vsgraysim/engine/VideoInterop.h>
#include "VoxelDeviceContext.h"
#include <QCoreApplication>
#include <QProcess>
#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
#include <QTimer>
#include <QSocketNotifier>
#include <QDebug>
#include <fcntl.h>

namespace {
using namespace vsgraysim::render;
class SharedEarthWindow final:public vsgraysim::viewport3d::QtVoxelSurface {
    vsgraysim::engine::stream::VideoLink link_;
    QProcess worker_;
    QTimer timer_;
    QSocketNotifier incoming_{link_.fd[0],QSocketNotifier::Read};
    std::shared_ptr<VoxelDeviceContext> device_;
    std::unique_ptr<SharedViewportReceiver> reader_;
    std::unique_ptr<NativeVoxelPresentation> output_;
    unsigned limit_,count_=0;
    bool dirty_=false;
    QPointF last_,drag_;
    void send(char kind,int a=0,int b=0){
        if(worker_.state()!=QProcess::NotRunning)
            worker_.write(QByteArray(1,kind)+" "+QByteArray::number(a)+" "+QByteArray::number(b)+"\n");
    }
    void flushDrag(){
        const auto delta=drag_.toPoint();
        if(delta.isNull())return;
        send('d',delta.x(),delta.y());
        drag_-=delta;
    }
    void display(){
        if(!isExposed()||width()<=0||height()<=0)return;
        if(!output_){
            auto instance=sharedInstance();
            const auto surface=QVulkanInstance::surfaceForWindow(this);
            if(!surface)throw std::runtime_error("no presentation surface");
            auto adapter=selectVulkanAdapter(instance->vk(),surface);
            auto device=VoxelDeviceContext::acquire(instance,adapter,VulkanWorkload::Display);
            if(device_&&device!=device_)throw std::runtime_error("shared viewport device changed");
            device_=std::move(device);
            if(!reader_)reader_=std::make_unique<SharedViewportReceiver>(link_.fd[0],device_);
            output_=std::make_unique<NativeVoxelPresentation>(device_->vk(),adapter,
                std::make_shared<vsgraysim::render::VulkanSurface>(instance,surface,false));
            output_->setPresentationCallbacks(this,[](void* ctx) noexcept{
                auto w=static_cast<SharedEarthWindow*>(ctx);w->vulkanInstance()->presentAboutToBeQueued(w);
            },[](void* ctx) noexcept{
                auto w=static_cast<SharedEarthWindow*>(ctx);w->vulkanInstance()->presentQueued(w);
            });
        }
        const bool received=reader_->poll();
        if(received)incoming_.setEnabled(true);
        // The descriptor wakes us for a new image. Only poll while the GPU
        // copy fence or an unavailable swapchain image needs a retry.
        if(!incoming_.isEnabled())timer_.start(1);
        dirty_|=received;
        if(!dirty_||!reader_->source().image)return;
        const auto result=output_->present({uint32_t(qRound(width()*devicePixelRatio())),
            uint32_t(qRound(height()*devicePixelRatio()))},reader_->source(),0);
        if(result.status==VK_NOT_READY||result.status==VK_TIMEOUT||result.status==VK_ERROR_OUT_OF_DATE_KHR){
            timer_.start(2);
            return;
        }
        if(result.status!=VK_SUCCESS&&result.status!=VK_SUBOPTIMAL_KHR)
            throw std::runtime_error("shared swapchain failed");
        recordPerformance(result);
        dirty_=false;
        if(!count_)qInfo()<<"Vulkan shared viewport presented, worker"<<worker_.processId()<<"tick"<<reader_->tick();
        if(++count_==limit_){
            qInfo()<<"Shared Earth completed"<<count_<<"presentations";
            QCoreApplication::quit();
        }
    }
public:
    SharedEarthWindow(const QString& path,unsigned frames):limit_(frames){
        resize(1120,630);
        setTitle(QStringLiteral("体素地球 · 共享 GPU · 正在加载地形"));
        const auto child=link_.fd[1];
        worker_.setChildProcessModifier([child]{if(::fcntl(child,F_SETFD,0)<0)::_exit(125);});
        worker_.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        connect(&worker_,&QProcess::readyReadStandardOutput,this,[this]{
            while(worker_.canReadLine())setTitle(QString::fromUtf8(worker_.readLine()).trimmed()+QStringLiteral(" · 共享 GPU"));
        });
        connect(&worker_,&QProcess::errorOccurred,this,[](auto){QCoreApplication::exit(1);});
        connect(&worker_,&QProcess::finished,this,[](int,auto){QCoreApplication::exit(1);});
        worker_.start(QCoreApplication::applicationFilePath(),{"--gpu-producer",QString::number(child),path});
        connect(&worker_,&QProcess::started,this,[this]{::close(link_.fd[1]);link_.fd[1]=-1;});
        connect(&timer_,&QTimer::timeout,this,[this]{
            try{display();}catch(const std::exception& e){qCritical()<<e.what();QCoreApplication::exit(1);}
        });
        timer_.setSingleShot(true);
        timer_.setTimerType(Qt::PreciseTimer);
        connect(&incoming_,&QSocketNotifier::activated,this,[this]{
            incoming_.setEnabled(false);
            timer_.start(0);
        });
        connect(&worker_,&QProcess::bytesWritten,this,[this]{if(!worker_.bytesToWrite())flushDrag();});
        timer_.start(0);
    }
    ~SharedEarthWindow()override{
        incoming_.setEnabled(false);
        timer_.stop();
        worker_.blockSignals(true);
        worker_.closeWriteChannel();
        if(!worker_.waitForFinished(1500)){worker_.kill();worker_.waitForFinished();}
    }
    bool event(QEvent* e)override{
        if(e->type()==QEvent::PlatformSurface&&static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType()
           ==QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)output_.reset();
        if(e->type()==QEvent::Expose||e->type()==QEvent::Resize){dirty_=true;timer_.start(0);}
        if(e->type()==QEvent::FocusOut)send('f');
        return QtVoxelSurface::event(e);
    }
    void keyPressEvent(QKeyEvent* e)override{if(!e->isAutoRepeat())send('k',e->key(),1);}
    void keyReleaseEvent(QKeyEvent* e)override{if(!e->isAutoRepeat())send('k',e->key(),0);}
    void mousePressEvent(QMouseEvent* e)override{
        last_=e->position();
        if(e->button()==Qt::RightButton){
            auto scale=std::min(width()/1120.,height()/630.);
            if(scale>0)send('p',qRound((last_.x()-width()*.5)/scale+560),qRound((last_.y()-height()*.5)/scale+315));
        }
    }
    void mouseMoveEvent(QMouseEvent* e)override{
        if(e->buttons().testFlag(Qt::LeftButton)){
            drag_+=e->position()-last_;
            if(!worker_.bytesToWrite())flushDrag();
        }
        last_=e->position();
    }
    void mouseReleaseEvent(QMouseEvent*)override{flushDrag();}
    void wheelEvent(QWheelEvent* e)override{flushDrag();send('w',e->angleDelta().y());}
};
}
int roamSharedEarth(const QString& plan,unsigned limit){
    SharedEarthWindow window(plan,limit);
    window.show();
    return QCoreApplication::exec();
}
