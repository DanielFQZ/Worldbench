import QtQuick
import "Theme.js" as Theme

Canvas {
    id: icon
    property string kind:""
    property color ink:Theme.text
    implicitWidth:18; implicitHeight:18
    onAvailableChanged:if(available)requestPaint()
    onKindChanged:requestPaint()
    onInkChanged:requestPaint()
    onVisibleChanged:if(visible)requestPaint()
    onPaint:{
        const c=getContext("2d")
        c.reset()
        c.scale(width/24,height/24)
        c.lineWidth=1.8;c.lineJoin="round";c.lineCap="round";c.strokeStyle=ink;c.fillStyle=ink
        function line(p) {
            c.moveTo(p[0],p[1])
            for(let i=2;i<p.length;i+=2)c.lineTo(p[i],p[i+1])
        }
        function ring(x,y,r){c.moveTo(x+r,y);c.arc(x,y,r,0,Math.PI*2)}
        c.beginPath()
        switch(kind){
        case "mappingPlus":
            line([4,12,20,12]);line([12,4,12,20]);break
        case "mappingTree":
            line([12,2,5,11,8,11,3,18,21,18,16,11,19,11,12,2]);line([12,18,12,22]);break
        case "mappingBuilding":
            line([3,21,21,21,21,11,14,11,14,3,5,3,5,21]);line([14,11,14,21])
            for(let y of [7,11,15])line([8,y,11,y])
            break
        case "part":case "partSubtract":
            c.rect(3,3,18,18);line([3,9,21,9])
            if(kind==="partSubtract")line([8,15,16,15])
            break
        case "graphGroup":
            c.rect(2,3,20,18);line([2,8,22,8])
            c.rect(5,11,5,4);c.rect(14,14,5,4);line([10,13,12,13,12,16,14,16]);break
        case "markers":
            c.moveTo(12,22);c.bezierCurveTo(9,18,4,13,4,9)
            c.arc(12,9,8,Math.PI,2*Math.PI)
            c.bezierCurveTo(20,13,15,18,12,22);ring(12,9,2.75);break
        case "partitions":
            for(let x of [2,13])for(let y of [2,13])c.rect(x,y,9,9)
            break
        case "marker_spawn":
            line([3,20,12,3,21,20,12,16,3,20]);line([12,3,12,16]);break
        case "marker_place":
            line([5,22,5,3,12,3,13,5,21,5,18,9,21,13,12,13,11,11,5,11]);break
        case "marker_region":
            line([12,2,21,6,20,14,17,18,12,22,7,18,4,14,3,6,12,2]);line([8,11,11,14,16,9]);break
        case "marker_biome":
            c.moveTo(5,17);c.bezierCurveTo(1,7,10,6,21,3);c.bezierCurveTo(20,17,14,22,5,17)
            line([3,21,14,10]);break
        case "marker_note":
            line([3,4,21,4,21,17,11,17,6,21,6,17,3,17,3,4]);line([7,9,17,9]);line([7,13,13,13]);break
        case "marker_fill":
            line([3,8,12,3,21,8,12,13,3,8]);line([3,12,12,17,21,12]);line([3,16,12,21,21,16]);break
        case "partitionAdd":c.rect(3,3,18,18);line([7,12,17,12]);line([12,7,12,17]);break
        case "partitionMagnet":line([3,15,3,4,8,4,8,15]);c.arc(12,15,4,Math.PI,0,true);line([16,15,16,4,21,4,21,15]);c.arc(12,15,9,0,Math.PI);line([3,9,8,9]);line([16,9,21,9]);break
        case "partitionHide":case "partitionLoad":
            line([2,12,7,7,12,6,17,7,22,12,17,17,12,18,7,17,2,12]);ring(12,12,3)
            if(kind==="partitionLoad")line([3,3,21,21])
            break
        case "cursor":line([5,2,20,13,13,14,10,22,5,2]);break
        case "tool0":line([1,20,9,6,15,16,19,11,23,20]);line([18,2,18,9]);line([15,5,18,2,21,5]);break
        case "tool1":line([2,17,7,10,17,10,22,17]);line([2,21,22,21]);break
        case "tool2":line([3,8,7,8,10,19,14,19,17,8,21,8]);line([12,2,12,13]);line([9,10,12,13,15,10]);break
        case "tool3":line([3,8,7,8,10,19,14,19,17,8,21,8]);line([12,13,12,2]);line([9,5,12,2,15,5]);break
        case "update":line([12,3,12,15]);line([6,9,12,15,18,9]);line([3,15,3,20,21,20,21,15]);break
        case "tool4":line([7,16,18,3,22,7,11,20,7,16]);line([8,17,3,21,9,22]);break
        case "tool5":c.moveTo(1,17);c.bezierCurveTo(7,2,16,2,23,17);line([1,21,23,21]);break
        case "tool6":c.setLineDash([3,2]);c.rect(2,3,20,18);break
        case "circle":ring(12,12,8);break
        case "square":c.rect(4,4,16,16);break
        case "sphere":ring(12,12,9);c.moveTo(3,12);c.bezierCurveTo(6,16,18,16,21,12);break
        case "linear":line([3,5,7,5,20,19]);break
        case "constant":line([3,5,18,5,18,19,21,19]);break
        case "soft":c.moveTo(3,5);c.bezierCurveTo(15,5,9,19,21,19);break
        case "up":case "down":case "both":
            line([12,3,12,21])
            if(kind!=="down")line([6,9,12,3,18,9])
            if(kind!=="up")line([6,15,12,21,18,15])
            break
        case "sun":case "environment":
            ring(12,12,5)
            for(let i=0;i<8;i++){
                const x=Math.cos(i*Math.PI/4),y=Math.sin(i*Math.PI/4)
                line([12+x*8,12+y*8,12+x*10,12+y*10])
            }
            break
        case "hidden":line([3,3,21,21])
        case "solo":c.moveTo(2,12);c.bezierCurveTo(8,2,16,2,22,12);c.bezierCurveTo(16,22,8,22,2,12);ring(12,12,3);break
        case "check":line([4,12,10,18,21,6]);break
        case "info":ring(12,12,9);line([12,11,12,17]);ring(12,7,0.6);break
        case "grip":for(let i of [9,15])for(let j of [6,12,18])ring(i,j,.7);break
        case "scene":
            line([2,15,12,10,22,15,12,21,2,15]);line([6,12,10,4,14,10]);ring(18,6,2);break
        case "graph":case "range":
            ring(5,6,3);ring(5,18,3);ring(19,12,3);line([8,6,12,6,12,18,8,18]);line([12,12,16,12]);break
        case "生成":case "地形":case "terrain":
            line([2,19,9,6,13,13,17,8,22,19,2,19]);line([7,10,9,12,11,10]);break
        case "塑形":
            line([3,3,3,21,21,21]);c.moveTo(6,17);c.bezierCurveTo(14,16,9,6,20,5);break
        case "侵蚀":
            line([3,5,11,5,11,11,16,11,16,16,21,16]);line([3,11,7,11,7,17,12,17,12,21]);break
        case "选区":ring(12,12,7);line([12,2,12,7]);line([12,17,12,22]);line([2,12,7,12]);line([17,12,22,12]);break
        case "合成": case "material": case "materialRange":
            line([2,8,12,3,22,8,12,13,2,8]);line([2,12,12,17,22,12]);line([2,16,12,21,22,16]);break
        case "输出":case "输入":
            if(kind==="输入"){c.translate(24,0);c.scale(-1,1)}
            line([12,4,4,4,4,20,12,20]);line([9,12,22,12]);line([17,7,22,12,17,17]);break
        case "open":
            line([3,9,12,14,21,9,21,17,12,22,3,17,3,9]);line([12,14,12,22])
            line([3,9,1,4,10,1,12,5,14,1,23,4,21,9]);line([3,9,12,5,21,9]);break
        case "空间":case "closed":
            line([3,7,12,2,21,7,21,17,12,22,3,17,3,7,12,12,21,7]);line([12,12,12,22]);break
        case "噪声":
            c.moveTo(2,12);c.bezierCurveTo(6,-12,16,36,22,12);line([3,19,6,15,9,18]);break
        case "运算":
            line([3,6,10,6]);line([6.5,2.5,6.5,9.5]);line([14,6,21,6]);line([4,14,10,20]);line([10,14,4,20]);line([14,15,21,15]);line([14,19,21,19]);break
        case "water":case "water-node":
            c.moveTo(12,2);c.bezierCurveTo(9,7,5,11,5,15);c.arc(12,15,7,Math.PI,0,true);c.bezierCurveTo(19,11,15,7,12,2);line([8,15,9,17,11,18]);break
        case "excludeSea":
            line([2,10,7,8,12,10,17,8,22,10]);line([2,16,7,14,12,16,17,14,22,16]);line([4,3,20,21]);break
        case "lake":
            line([2,15,7,13,12,15,17,13,22,15]);line([3,20,7,18,12,20,17,18,21,20]);line([2,10,8,4,13,10,17,6,22,10]);break
        case "falls":
            line([2,5,10,5,10,17,16,17]);line([2,9,6,9,6,21,22,21]);line([14,4,14,13]);line([18,6,18,13]);line([21,11,18,14,15,11]);break
        case "road":line([3,21,8,3]);line([21,21,16,3]);line([12,4,12,8]);line([12,13,12,19]);break
        case "riverProfile":case "river":
            c.moveTo(5,2);c.bezierCurveTo(20,10,-6,15,9,22)
            c.moveTo(14,2);c.bezierCurveTo(29,10,3,15,18,22);break
        case "宏":case "macro":
            line([5,3,19,3,19,21,5,21,5,3]);line([2,8,5,8]);line([2,16,5,16]);line([19,12,22,12]);line([9,9,12,12,9,15]);line([13,15,16,15]);break
        case "expand":
            line([9,3,3,3,3,9]);line([3,3,10,10]);line([21,15,21,21,15,21]);line([21,21,14,14]);break
        case "enter":
            line([13,3,21,3,21,21,13,21]);line([2,12,15,12]);line([10,7,15,12,10,17]);break
        case "listRemove":
            for(let y of [5,12,19])line([3,y,4,y])
            line([8,5,21,5]);line([8,12,13,12]);line([8,19,11,19]);line([15,18,22,18]);break
        case "dismiss":
            line([5,5,19,19]);line([19,5,5,19]);break
        case "trash":
            line([3,6,21,6]);line([6,7,7,21,17,21,18,7]);line([9,5,9,3,15,3,15,5]);line([10,10,10,17]);line([14,10,14,17]);break
        case "mapping":
            for (const y of [3,10,17]) { c.rect(2,y,5,4);line([10,y+2,14,y+2]);c.rect(17,y,5,4) }
            break
        case "unlink":
            line([4,3,21,20]);line([14,4,18,2,22,6,20,10]);line([10,20,6,22,2,18,4,14]);break
        case "link":
            c.moveTo(11,8);c.bezierCurveTo(22,-6,27,8,15,13)
            c.moveTo(13,16);c.bezierCurveTo(2,30,-3,16,9,11);line([8,16,16,8]);break
        case "folder":line([2,6,9,6,11,8,22,8,22,20,2,20,2,6]);line([2,10,22,10]);break
        case "new":line([5,3,15,3,19,7,19,21,5,21,5,3]);line([8,13,16,13]);line([12,9,12,17]);break
        case "copy":c.rect(8,8,12,13);line([15,5,15,3,3,3,3,16,5,16]);break
        case "paste":line([7,5,4,5,4,21,20,21,20,5,17,5]);c.rect(8,3,8,4);line([8,12,16,12]);line([8,16,13,16]);break
        case "cut":ring(6,17,3);ring(18,17,3);line([8,15,19,3]);line([16,15,5,3]);break
        case "edit":line([4,16,17,3,21,7,8,20,3,21,4,16]);line([14,6,18,10]);break
        case "undo":case "redo":
            if(kind==="redo"){c.translate(24,0);c.scale(-1,1)}
            line([9,4,3,10,9,16]);line([3,10,14,10]);c.bezierCurveTo(20,10,21,13,21,19);break
        case "settings":
            line([3,6,8,6]);ring(10,6,2);line([12,6,21,6]);line([3,12,14,12]);ring(16,12,2);line([18,12,21,12]);line([3,18,5,18]);ring(7,18,2);line([9,18,21,18]);break
        case "save":
            line([4,3,16,3,21,8,21,21,4,21,4,3]);c.rect(8,13,9,8);c.rect(8,3,7,5);break
        case "filter":line([2,4,22,4,14,13,14,19,10,21,10,13,2,4]);break
        case "search":ring(10,10,6.7);line([15,15,21,21]);break
        case "applySelection":line([21,12,4,12]);line([11,5,4,12,11,19]);break
        case "browseReference":
            line([3,5,9,5,11,7,20,7,20,10]);line([3,5,3,18,9,18]);line([3,9,11,9])
            ring(15,14,4.5);line([18.5,17.5,22,21]);break
        case "all":for(let x of [4,14])for(let y of [4,14])c.rect(x,y,6,6);break
        default:ring(5,6,2.5);ring(5,18,2.5);ring(19,12,2.5);line([8,6,12,6,12,18,8,18]);line([12,12,16,12])
        }
        c.stroke()
    }
}
