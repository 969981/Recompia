// Shared by the four; os_android_hands.cpp Numbers and Push are the same. Centimetres, in the hand's frame: its origin in the middle of the buttons' plate, +z out of
// it, +y away from the wearer, x right.
layout(std140, set = 0, binding = 0) uniform Numbers {
    mat4 uPart[7];      // where each part is now, from its rest: shell, two buttons, stick, trigger, squeeze, brow
    vec4 uGrip[3];      // rows: hand frame to the grip pose (along the handle = z, its back = y), w its place
    vec4 uHi, uLo, uSys, uStick;   // where the signs are; w: how far that one is pressed
    vec4 uSun;          // w: how soft the edge of its light is
    vec4 uTint;         // w: how much of the whole is there
    vec4 uCol;          // of the glow; w: +1 right hand, -1 left
    vec4 uEyes;         // lid 0..1, slant (+ keen, - worried), glad arcs 0..1
    vec4 uMouth;        // of the level meter: how lively, its curve; w: the trigger
    vec4 uGaze;         // xy; z: the grip, w: the breath's time
    vec4 uFC, uFN;      // the face: where, which way; w its size
    vec4 uLag;          // cm: how far the glow stays behind
    vec4 uSkin;         // the shell's colour
    vec4 uFace[3];      // where in uArt the eye, the mouth and a cell of its meter are
    vec4 uCard[40];     // four for each picture that stands in the room: its middle (w kind: 0 round body, 1 flat with the glow's colours, 2 as it is, 3 as it is but in the glow's colour),
                        // half its width (w the line round it, cm), half its height (w cm for all of alpha), where it is in uArt
};
layout(set = 0, binding = 1) uniform sampler2D uArt;   // nxrt/hand_art.h
layout(push_constant) uniform Push {
    mat4 uVP;           // hand frame to clip
    vec4 uEye;          // w: cm outwards along the normal; a line's width
    vec4 uFlat;         // a colour; w: how much the band breathes, below 0: these are lines; of the cards which layer
};
