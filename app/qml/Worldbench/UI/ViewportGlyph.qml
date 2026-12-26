import QtQuick
import "Theme.js" as Theme

Canvas {
  id:root
  required property string glyph
  property color ink:Theme.text
  implicitWidth:24
  implicitHeight:24
  onGlyphChanged:requestPaint()
  onInkChanged:requestPaint()
  onVisibleChanged:if(visible)requestPaint()
  onPaint:{
   var c=getContext("2d");c.reset();c.translate(width/2-12,height/2-12);c.strokeStyle=root.ink;c.fillStyle=c.strokeStyle;c.lineWidth=1.6;c.lineCap="round";c.lineJoin="round";c.beginPath()
   if(root.glyph.indexOf("tip_")===0){
    if(root.glyph==="tip_box") c.rect(4,4,16,16)
    else c.arc(12,12,8.5,0,Math.PI*2)
    c.stroke()
    if(root.glyph==="tip_soft"){
     for(var rad=7;rad>0;rad-=2){c.beginPath();c.globalAlpha=.22;c.arc(12,12,rad,0,Math.PI*2);c.fill()}
     c.globalAlpha=1
    }else{
     c.globalAlpha=.27;c.fill();c.globalAlpha=1
    }
   }else if(root.glyph.indexOf("brush_")===0){
    var mode=root.glyph.slice(6)
    if(mode==="standard"){
     c.moveTo(2,18);c.bezierCurveTo(9,18,7,9,12,9);c.bezierCurveTo(17,9,15,18,22,18)
     c.moveTo(9,5);c.lineTo(12,2);c.lineTo(15,5)
    }else if(mode==="clay"){
     c.moveTo(2,18);c.lineTo(6,18);c.lineTo(9,10);c.lineTo(15,10);c.lineTo(18,18);c.lineTo(22,18)
     c.moveTo(6,6);c.lineTo(18,6);c.moveTo(8,14);c.lineTo(16,14)
    }else if(mode==="inflate"){
     c.arc(12,12,6,0,Math.PI*2)
     for(var j=0;j<4;j++){c.moveTo(12,2);c.lineTo(12,4);c.translate(12,12);c.rotate(Math.PI/2);c.translate(-12,-12)}
    }else if(mode==="move"){
     for(var j=0;j<4;j++){c.moveTo(12,12);c.lineTo(12,2);c.moveTo(9,5);c.lineTo(12,2);c.lineTo(15,5);c.translate(12,12);c.rotate(Math.PI/2);c.translate(-12,-12)}
    }else if(mode==="twist"){
     for(var j=0;j<=64;j++){var a=j*.17,r=j*.15;c.lineTo(12+Math.cos(a)*r,12+Math.sin(a)*r)}
    }else if(mode==="pinch"){
     c.moveTo(12,4);c.lineTo(12,20)
     for(var j=0;j<2;j++){c.moveTo(2,12);c.lineTo(9,12);c.moveTo(6,9);c.lineTo(9,12);c.lineTo(6,15);c.translate(24,0);c.scale(-1,1)}
    }else if(mode==="crease"){
     c.moveTo(2,8);c.lineTo(8,8);c.lineTo(12,19);c.lineTo(16,8);c.lineTo(22,8)
     c.moveTo(12,3);c.lineTo(12,10)
    }else if(mode==="polish"){
     c.moveTo(3,19);c.lineTo(21,19);c.moveTo(2,13);c.lineTo(9,8);c.lineTo(13,13);c.lineTo(18,11)
     c.moveTo(18,2);c.lineTo(18,8);c.moveTo(15,5);c.lineTo(21,5)
    }else if(mode==="add" || mode==="carve"){
     c.moveTo(2,16);c.lineTo(6,16);c.quadraticCurveTo(12,mode==="add"?3:27,18,16);c.lineTo(22,16)
     c.moveTo(9,5);c.lineTo(15,5)
     if(mode==="add"){c.moveTo(12,2);c.lineTo(12,8)}
    }else if(mode==="smooth"){
     c.moveTo(2,8);c.lineTo(7,4);c.lineTo(12,9);c.lineTo(17,4);c.lineTo(22,8)
     c.moveTo(2,17);c.bezierCurveTo(8,8,16,24,22,15)
    }else if(mode==="paint"){
     c.moveTo(3,11);c.lineTo(11,3);c.lineTo(19,11);c.lineTo(11,19);c.closePath()
     c.moveTo(4,11);c.lineTo(18,11);c.moveTo(7,2);c.lineTo(11,7)
     c.moveTo(20,15);c.bezierCurveTo(14,23,26,23,20,15)
    }else if(mode==="erode"){
     c.moveTo(2,20);c.lineTo(7,20);c.lineTo(7,10);c.lineTo(12,10);c.lineTo(12,4);c.lineTo(2,4)
     c.rect(16,6,3,3);c.rect(12,13,3,3);c.rect(18,18,3,3)
    }else{
     c.moveTo(2,12);c.lineTo(22,12)
     if(mode!=="fill"){c.moveTo(12,2);c.lineTo(12,9);c.moveTo(8,5);c.lineTo(12,9);c.lineTo(16,5)}
     if(mode!=="trim"){c.moveTo(12,22);c.lineTo(12,15);c.moveTo(8,19);c.lineTo(12,15);c.lineTo(16,19)}
    }
    c.stroke()
   }else if(root.glyph.indexOf("mode_")===0){
    if(root.glyph==="mode_hollow"){c.rect(2,2,20,20);c.rect(7,7,10,10)}
    else if(root.glyph==="mode_frame"){c.rect(2,7,14,14);c.rect(8,2,14,14);c.moveTo(2,7);c.lineTo(8,2);c.moveTo(16,21);c.lineTo(22,16);c.moveTo(2,21);c.lineTo(8,16);c.moveTo(16,7);c.lineTo(22,2)}
    else {c.rect(2,3,13,14);c.rect(9,9,13,13);c.moveTo(12,16);c.lineTo(20,16);if(root.glyph==="mode_replace"){c.moveTo(17,13);c.lineTo(20,16);c.lineTo(17,19)}}
    c.stroke()
   }else if(root.glyph==="transparentWater"){
    c.moveTo(12,2);c.bezierCurveTo(9,6,6,9,6,12)
    c.bezierCurveTo(6,20,18,20,18,12);c.bezierCurveTo(18,9,15,6,12,2)
    c.moveTo(9,12);c.quadraticCurveTo(10,15,12,15)
    c.moveTo(2,20);c.bezierCurveTo(6,16,8,24,12,20);c.bezierCurveTo(16,16,18,24,22,20);c.stroke()
   }else if(root.glyph==="primitives"){
    c.moveTo(12,2);c.lineTo(17,10);c.lineTo(7,10);c.closePath()
    c.rect(2,13,8,8);c.moveTo(22,17);c.arc(18,17,4,0,Math.PI*2);c.stroke()
   }else if(root.glyph==="sculpt"){
    c.moveTo(9,14);c.lineTo(18,3);c.bezierCurveTo(20,1,23,4,21,6);c.lineTo(11,16);c.closePath()
    c.moveTo(9,14);c.bezierCurveTo(3,13,6,19,2,21);c.bezierCurveTo(7,22,12,20,11,16)
    c.moveTo(15,19);c.lineTo(22,19);c.stroke()
   }else if(root.glyph.indexOf("shape_")===0){
    var shape=root.glyph.slice(6)
    if(shape==="cuboid"){c.rect(3,7,13,13);c.rect(8,2,13,13);c.moveTo(3,7);c.lineTo(8,2);c.moveTo(16,20);c.lineTo(21,15)}
    else if(shape==="cylinder"){c.ellipse(3,3,18,6);c.moveTo(3,6);c.lineTo(3,18);c.bezierCurveTo(3,22,21,22,21,18);c.lineTo(21,6)}
    else if(shape==="ellipsoid"){c.ellipse(3,2,18,20);c.ellipse(8,2,8,20);c.moveTo(3,12);c.lineTo(21,12)}
    else if(shape==="cone"){c.moveTo(3,19);c.lineTo(12,2);c.lineTo(21,19);c.ellipse(3,16,18,6)}
    else if(shape==="pyramid"){c.moveTo(12,2);c.lineTo(2,18);c.lineTo(12,22);c.lineTo(22,18);c.closePath();c.moveTo(12,2);c.lineTo(12,22);c.moveTo(2,18);c.lineTo(22,18)}
    else if(shape==="polygon"){for(var i=0;i<6;i++){var a=i*Math.PI/3;var x=12+10*Math.cos(a),y=12+10*Math.sin(a);if(i)c.lineTo(x,y);else c.moveTo(x,y)}c.closePath()}
    else if(shape==="slope"){c.moveTo(2,20);c.lineTo(21,3);c.lineTo(21,20);c.closePath();c.moveTo(6,20);c.lineTo(21,7)}
    else if(shape==="verticalSlope"){c.moveTo(3,2);c.lineTo(3,22);c.lineTo(21,22);c.closePath();c.moveTo(3,2);c.lineTo(8,2);c.lineTo(22,17);c.lineTo(21,22)}
    else if(shape==="stairs"){c.moveTo(2,21);c.lineTo(2,16);c.lineTo(8,16);c.lineTo(8,10);c.lineTo(14,10);c.lineTo(14,4);c.lineTo(21,4);c.lineTo(21,21);c.closePath()}
    else if(shape==="dome"){c.arc(12,18,10,Math.PI,2*Math.PI);c.lineTo(2,18);c.moveTo(12,8);c.bezierCurveTo(6,12,6,18,12,18)}
    else if(shape==="wall"){c.rect(2,3,20,18);c.moveTo(2,9);c.lineTo(22,9);c.moveTo(2,15);c.lineTo(22,15);c.moveTo(9,3);c.lineTo(9,9);c.moveTo(16,9);c.lineTo(16,15)}
    else {c.moveTo(2,15);c.lineTo(15,6);c.lineTo(23,11);c.lineTo(10,21);c.closePath();c.moveTo(7,12);c.lineTo(15,17)}
    c.stroke()
   }else if(root.glyph==="duplicate"){
    c.rect(8,8,12,12);c.moveTo(5,15);c.lineTo(4,15);c.lineTo(4,4);c.lineTo(15,4);c.lineTo(15,5);c.stroke()
   }else if(root.glyph==="close"){
    c.moveTo(6,6);c.lineTo(18,18);c.moveTo(18,6);c.lineTo(6,18);c.stroke()
   }else if(root.glyph==="cursor"){
    c.moveTo(5,2);c.lineTo(20,13);c.lineTo(13,14);c.lineTo(10,22);c.closePath();c.stroke()
   }else if(root.glyph==="cube"||root.glyph==="blockAdd"||root.glyph==="blockRemove"){
    c.moveTo(3,7);c.lineTo(11,3);c.lineTo(19,7);c.lineTo(19,16);c.lineTo(11,20);c.lineTo(3,16);c.closePath();c.moveTo(3,7);c.lineTo(11,11);c.lineTo(19,7);c.moveTo(11,11);c.lineTo(11,20);c.stroke()
    if(root.glyph!=="cube"){c.fillStyle=Theme.panel;c.fillRect(13,13,11,11);c.beginPath();c.moveTo(14,18);c.lineTo(22,18);if(root.glyph==="blockAdd"){c.moveTo(18,14);c.lineTo(18,22)}c.stroke()}
   }else if(root.glyph==="selectionBox"){
    c.setLineDash([3,2]);c.rect(2,7,14,14);c.rect(8,2,14,14);c.moveTo(2,7);c.lineTo(8,2);c.moveTo(16,21);c.lineTo(22,16);c.stroke()
   }else if(root.glyph==="pivot"){
    c.rect(8,8,8,8);c.moveTo(12,2);c.lineTo(12,8);c.moveTo(12,16);c.lineTo(12,22);c.moveTo(2,12);c.lineTo(8,12);c.moveTo(16,12);c.lineTo(22,12);c.stroke()
   }else if(root.glyph==="door"){
    c.moveTo(3,21);c.lineTo(3,3);c.lineTo(21,3);c.lineTo(21,21);c.moveTo(7,21);c.lineTo(7,7);c.lineTo(17,7);c.lineTo(17,21);c.moveTo(1,21);c.lineTo(23,21);c.stroke();c.beginPath();c.setLineDash([2,2]);c.moveTo(10,11);c.lineTo(14,11);c.lineTo(14,18);c.lineTo(10,18);c.closePath();c.stroke()
   }else if(root.glyph==="sliders"){
    c.moveTo(3,5);c.lineTo(21,5);c.moveTo(3,12);c.lineTo(21,12);c.moveTo(3,19);c.lineTo(21,19);c.stroke();c.fillStyle=Theme.panel;for(var pair of [[8,5],[16,12],[10,19]]){c.fillRect(pair[0]-2,pair[1]-3,4,6);c.strokeRect(pair[0]-2,pair[1]-3,4,6)}
   }else if(root.glyph==="collapse"){
    c.moveTo(15,5);c.lineTo(8,12);c.lineTo(15,19);c.stroke()
   }else if(root.glyph==="move"){
    c.moveTo(3,12);c.lineTo(21,12);c.moveTo(12,3);c.lineTo(12,21);c.moveTo(6,9);c.lineTo(3,12);c.lineTo(6,15);c.moveTo(18,9);c.lineTo(21,12);c.lineTo(18,15);c.moveTo(9,6);c.lineTo(12,3);c.lineTo(15,6);c.moveTo(9,18);c.lineTo(12,21);c.lineTo(15,18);c.stroke()
   }else if(root.glyph==="rotate"){
    c.ellipse(2,7,20,10);c.stroke();c.beginPath();c.ellipse(7,2,10,20);c.stroke();c.beginPath();c.moveTo(19,4);c.lineTo(21,8);c.lineTo(17,8);c.stroke()
   }else if(root.glyph==="scale"){
    c.rect(3,14,7,7);c.moveTo(10,14);c.lineTo(20,4);c.moveTo(13,4);c.lineTo(20,4);c.lineTo(20,11);c.stroke()
   }else if(root.glyph==="focus"){
    c.moveTo(3,8);c.lineTo(3,3);c.lineTo(8,3);c.moveTo(16,3);c.lineTo(21,3);c.lineTo(21,8);c.moveTo(21,16);c.lineTo(21,21);c.lineTo(16,21);c.moveTo(8,21);c.lineTo(3,21);c.lineTo(3,16);c.moveTo(8,12);c.lineTo(16,12);c.moveTo(12,8);c.lineTo(12,16);c.stroke()
            }else if(root.glyph==="refresh"){
                c.arc(12,12,8,Math.PI+0.22,Math.PI*2-0.42)
                c.lineTo(19.3,4);c.moveTo(19.3,8.7);c.lineTo(14.6,8.7)
                c.moveTo(19.8,13.75);c.arc(12,12,8,0.22,Math.PI-0.42)
                c.lineTo(4.7,20);c.moveTo(4.7,15.3);c.lineTo(9.4,15.3);c.stroke()
   }else if(root.glyph==="reset"){
    c.arc(12,12,8,-.9,4.1);c.stroke();c.beginPath();c.moveTo(3,6);c.lineTo(5,1);c.moveTo(3,6);c.lineTo(9,6);c.stroke()
   }else if(root.glyph==="sun"){
    c.arc(12,12,4,0,Math.PI*2);c.stroke();c.beginPath();for(var a=0;a<8;a++){var t=a*Math.PI/4;c.moveTo(12+7*Math.cos(t),12+7*Math.sin(t));c.lineTo(12+10*Math.cos(t),12+10*Math.sin(t))}c.stroke()
   }else if(root.glyph==="map"){
    c.moveTo(2,5);c.lineTo(8,2);c.lineTo(16,5);c.lineTo(22,2);c.lineTo(22,19);c.lineTo(16,22);c.lineTo(8,19);c.lineTo(2,22);c.closePath();c.moveTo(8,2);c.lineTo(8,19);c.moveTo(16,5);c.lineTo(16,22);c.stroke()
   }else if(root.glyph==="eye"||root.glyph==="eyeOff"){
    c.moveTo(2,12);c.bezierCurveTo(8,3,16,3,22,12);c.bezierCurveTo(16,21,8,21,2,12);c.stroke();c.beginPath();c.arc(12,12,3,0,Math.PI*2);c.stroke();if(root.glyph==="eyeOff"){c.beginPath();c.moveTo(2,22);c.lineTo(22,2);c.stroke()}
   }else if(root.glyph==="grid"){
    c.rect(3,3,18,18);for(var n=9;n<21;n+=6){c.moveTo(n,3);c.lineTo(n,21);c.moveTo(3,n);c.lineTo(21,n)}c.stroke()
   }else if(root.glyph==="stats"){
    c.moveTo(4,20);c.lineTo(4,13);c.moveTo(10,20);c.lineTo(10,5);c.moveTo(16,20);c.lineTo(16,10);c.moveTo(22,20);c.lineTo(22,2);c.stroke()
   }else if(root.glyph==="magnet"){
    c.moveTo(4,4);c.lineTo(4,14);c.bezierCurveTo(4,24,20,24,20,14);c.lineTo(20,4);c.lineTo(15,4);c.lineTo(15,14);c.bezierCurveTo(15,18,9,18,9,14);c.lineTo(9,4);c.closePath();c.stroke();c.beginPath();c.moveTo(4,8);c.lineTo(9,8);c.moveTo(15,8);c.lineTo(20,8);c.stroke()
   }
  }
 }
