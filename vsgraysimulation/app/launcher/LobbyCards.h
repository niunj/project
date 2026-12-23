#pragma once
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QJsonObject>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QToolButton>
#include <QToolTip>
#include <algorithm>

namespace vsgraysim::gui {

enum class LobbySection { Worlds, Instances, Seats, Tasks };

// The grid and the table share one item model and selection. Paint only visible
// items, without creating widgets or rebuilding controls on every monitor frame.
class LobbyCardPainter final : public QStyledItemDelegate {
    const LobbySection section_;
    const QListView* view_;
    static QString cell(const QModelIndex& index,int column){
        return index.siblingAtColumn(column).data().toString();
    }
    static QColor stateColor(const QString& state){
        if(state=="异常"||state=="故障")return QColor("#ff928c");
        if(state=="暂停"||state=="等待订阅"||state=="排队中")return QColor("#efc47f");
        if(state=="就绪"||state=="工作中"||state=="运行中")return QColor("#74dac1");
        return QColor("#a4bddc");
    }
    static void text(QPainter& p,QRect bounds,const QString& value,int pixels,QColor color,
                     bool strong=false,bool right=false){
        if(bounds.width()<8)return;
        auto font=p.font();
        font.setPixelSize(pixels);
        font.setWeight(strong?QFont::DemiBold:QFont::Normal);
        p.setFont(font);
        p.setPen(color);
        p.drawText(bounds,(right?Qt::AlignRight:Qt::AlignLeft)|Qt::AlignVCenter|Qt::TextSingleLine,
                   p.fontMetrics().elidedText(value,Qt::ElideRight,bounds.width()));
    }
    // Decorative weather glyph, never a terrain preview. Use the live rain
    // reading when present, otherwise the authored preset of an idle scene.
    static void weather(QPainter& p,int w,int h,const QJsonObject& world){
        if(w<345||!world.contains("scenario_id"))return;
        const auto sample=world["sample"].toObject();
        const auto preset=world["environment"].toObject()["weather"].toObject()["initial"].toObject()["preset"].toString();
        const auto rain=sample["rain_mm_h"];
        const bool wet=rain.isDouble()?rain.toDouble()>0:preset=="rain";
        const bool sun=!wet&&preset=="clear";
        p.save();
        p.translate(w-184,0);
        p.setPen(Qt::NoPen);
        if(sun){
            QRadialGradient glow(118,50,57);
            glow.setColorAt(0,QColor(253,210,125,76));
            glow.setColorAt(1,Qt::transparent);
            p.setBrush(glow);p.drawEllipse(QPoint(118,50),57,57);
            p.setBrush(QColor("#ffd691"));p.drawEllipse(QPoint(118,50),16,16);
        }else{
            p.setBrush(QColor("#a5c3de"));
            QPainterPath cloud;
            cloud.setFillRule(Qt::WindingFill);
            cloud.addEllipse(QPointF(98,49),11,11);cloud.addEllipse(QPointF(114,43),16,16);
            cloud.addEllipse(QPointF(131,50),10,10);cloud.addRect(98,48,33,12);
            p.drawPath(cloud);
            if(wet){
                p.setPen(QPen(QColor("#78c4fd"),2,Qt::SolidLine,Qt::RoundCap));
                for(int x:{101,113,125})p.drawLine(x,66,x-4,74);
            }
        }
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(119,172,211,45));
        p.drawPolygon(QPolygon{{7,h},{64,h-42},{80,h-32},{101,h-43},{128,h-31},{171,h-55},{192,h-42},{192,h}});
        p.setBrush(QColor(104,165,201,69));
        p.drawPolygon(QPolygon{{40,h},{86,h-22},{104,h-17},{148,h-39},{164,h-26},{191,h-37},{191,h}});
        p.restore();
    }
public:
    LobbyCardPainter(LobbySection section,QListView* view):QStyledItemDelegate(view),section_(section),view_(view){}
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex&)const override{return view_->gridSize();}
    bool helpEvent(QHelpEvent* e,QAbstractItemView* v,const QStyleOptionViewItem&,const QModelIndex& index)override{
        if(e->type()!=QEvent::ToolTip)return false;
        QStringList lines;
        for(int col=0;col<index.model()->columnCount();++col){
            const auto value=cell(index,col);
            if(!value.isEmpty())lines<<index.model()->headerData(col,Qt::Horizontal).toString()+"  "+value;
        }
        if(section_==LobbySection::Instances&&!index.data(Qt::ToolTipRole).toString().isEmpty())
            lines<<index.data(Qt::ToolTipRole).toString();
        QToolTip::showText(e->globalPos(),lines.join('\n').toHtmlEscaped().replace("\n","<br>"),v->viewport());
        return true;
    }
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        auto& p=*painter;
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const auto box=option.rect.adjusted(3,3,-4,-4);
        p.translate(box.topLeft());
        const int w=box.width(),h=box.height();
        const bool selected=option.state.testFlag(QStyle::State_Selected);
        const bool hovered=option.state.testFlag(QStyle::State_MouseOver);
        const bool world=section_==LobbySection::Worlds;
        const QColor light("#eef5ff"),muted("#acc0d9"),accent("#89c6ff");
        QPainterPath shape;
        shape.addRoundedRect(QRectF(.5,.5,w-1,h-1),8,8);
        QLinearGradient fill(0,0,w,h);
        fill.setColorAt(0,selected?QColor("#21416a"):hovered?QColor("#263b55"):QColor("#202e41"));
        fill.setColorAt(1,selected?QColor("#244d72"):world?QColor("#273d55"):QColor("#1c293b"));
        p.fillPath(shape,fill);
        p.setClipPath(shape);
        const auto value=[&](int col){return cell(index,col);};
        if(world||section_==LobbySection::Instances){
            if(world)weather(p,w,h,index.data(Qt::UserRole).toJsonObject());
            const auto state=value(3);
            const auto label=world?value(0):value(1);
            const int right=world&&w>=345?160:14;
            text(p,{16,10,w-right-16,28},label,18,light,true);
            text(p,{16,41,w-right-16,21},world?"节点  "+value(1)+"     "+value(2):
                "实例  "+value(0)+"     版本  "+value(2),13,muted);
            const auto detail=world?value(5):"世界步  "+value(4);
            text(p,{16,67,w-right-16,22},detail,14,accent,true);
            const auto color=stateColor(state.section(" · ",-1));
            p.setPen(Qt::NoPen);p.setBrush(color);p.drawEllipse(QPoint(20,h-21),4,4);
            text(p,{31,h-33,w-164,24},state.isEmpty()?"重连中":state,13,color,true);
            text(p,{w-139,h-33,122,24},world?value(4):value(5)+" s",14,light,true,true);
        }else if(section_==LobbySection::Seats){
            const bool member=index.data(Qt::UserRole).toBool();
            const auto badge=member?QColor("#75d7c3"):accent;
            p.setPen(QPen(badge,1.6,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            if(member){
                p.drawEllipse(QPoint(23,h/2-4),4,4);
                p.drawArc(15,h/2+3,16,12,0,180*16);
            }else{
                for(int y:{h/2-4,h/2+1})p.drawPolyline(QPolygon{{14,y},{23,y+5},{32,y}});
                p.drawPolyline(QPolygon{{14,h/2-4},{23,h/2-9},{32,h/2-4}});
            }
            text(p,{44,0,w-60,h/2+3},value(0),14,light,true);
            text(p,{44,h/2-1,w-60,h/2},value(1),12,muted);
        }else{
            const auto state=value(2);
            const auto color=stateColor(state);
            const int reserve=state.size()>3?76:56;
            text(p,{12,3,w-reserve-14,24},value(0),14,light,true);
            text(p,{w-reserve,3,reserve-12,24},state,12,color,true,true);
            text(p,{12,27,w-139,h-30},value(1),12,muted);
            const auto counts=value(3).split(" / ");
            const auto publication=counts.size()==2?counts[0]+" 次  ·  "+counts[1]+(counts[1]=="—"?"":"/s"):value(3);
            text(p,{w-125,27,113,h-30},publication,12,accent,false,true);
        }
        p.setClipRect(QRect(0,0,w,h));
        p.setPen(QPen(selected?QColor("#66b6ff"):hovered?QColor("#6288af"):QColor("#35465e"),selected?2:1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
        p.restore();
    }
};

class LobbyGrid final : public QListView {
    const LobbySection section_;
    void fit(){
        // Reserve the vertical scrollbar before QListView lays out an icon row.
        // Otherwise its appearance can wrap the last column onto a new line.
        const int width=std::max(1,maximumViewportSize().width()-verticalScrollBar()->sizeHint().width()-4);
        const int minimum=section_==LobbySection::Tasks?256:section_==LobbySection::Seats?340:360;
        const int columns=std::clamp(width/minimum,1,section_==LobbySection::Worlds?2:4);
        const int height=section_==LobbySection::Seats?std::clamp((viewport()->height()-3)/4,48,62):
            section_==LobbySection::Tasks?62:142;
        const QSize size(width/columns,height);
        if(size!=gridSize())setGridSize(size);
    }
    void resizeEvent(QResizeEvent* event)override{QListView::resizeEvent(event);fit();}
    void mousePressEvent(QMouseEvent* event)override{
        // Keep the highlighted world in sync with the action bar on blank clicks.
        if(indexAt(event->pos()).isValid())QListView::mousePressEvent(event);
        else event->ignore();
    }
public:
    LobbyGrid(QTableWidget* source,LobbySection section):section_(section){
        setObjectName("lobbyGrid");
        setViewMode(IconMode);setMovement(Static);setResizeMode(Adjust);
        setFlow(LeftToRight);setWrapping(true);setUniformItemSizes(true);
        setMouseTracking(true);setSelectionMode(SingleSelection);setEditTriggers(NoEditTriggers);
        setSelectionBehavior(SelectRows);
        setVerticalScrollMode(ScrollPerPixel);setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setModel(source->model());
        setSelectionModel(source->selectionModel());
        setItemDelegate(new LobbyCardPainter(section,this));
        fit();
        // The card represents all columns, even when the first cell is unchanged.
        connect(model(),&QAbstractItemModel::dataChanged,this,[this](const QModelIndex& first,const QModelIndex& last){
            if(isVisible()&&last.column()>0)
                for(int r=first.row();r<=last.row();++r)viewport()->update(visualRect(model()->index(r,0)));
        });
    }
};

class LobbyViews final : public QStackedWidget {
    QTableWidget* table_;
    LobbyGrid* grid_;
public:
    LobbyViews(QTableWidget* table,LobbySection section):table_(table),grid_(new LobbyGrid(table,section)){
        addWidget(table_);addWidget(grid_);
    }
    void showCards(bool cards){
        const int row=table_->currentRow();
        setCurrentWidget(cards?static_cast<QWidget*>(grid_):table_);
        if(row<0)return;
        const auto index=table_->model()->index(row,0);
        table_->selectionModel()->setCurrentIndex(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
        if(cards)grid_->scrollTo(index);
        else table_->scrollTo(index);
    }
};
}
