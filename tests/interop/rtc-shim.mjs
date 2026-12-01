// Test-only RTCPeerConnection for Node: Google's libwebrtc (the engine inside Chromium) via @roamhq/wrtc.
// Its API predates "implicit" setLocalDescription(), which Trystero relies on, so we add that on top.
import wrtc from '@roamhq/wrtc'

export class RTCPeerConnection extends wrtc.RTCPeerConnection {
  async setLocalDescription(desc) {
    if (!desc) {
      desc = this.signalingState === 'have-remote-offer' ? await this.createAnswer() : await this.createOffer()
    }
    return super.setLocalDescription(desc)
  }
}
