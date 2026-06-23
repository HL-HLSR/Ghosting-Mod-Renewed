const dgram = require("dgram");

const textDecoder = new TextDecoder();

class Message {
  constructor(buffer, info) {
    this.buffer = buffer;
    this.socket = info;
    this.offset = 0;
  }

  readUInt8() {
    const result = this.buffer.slice(this.offset).readUInt8();
    this.offset += 1;
    return result;
  }

  readInt32() {
    const result = this.buffer.slice(this.offset).readInt32BE();
    this.offset += 4;
    return result;
  }
  
  readFloat() {
    const result = this.buffer.slice(this.offset).readFloatLE();
    this.offset += 4;
    return result;
  }

  readString() {
    const size = this.readInt32();
    const string = textDecoder.decode(this.buffer.slice(this.offset, this.offset + size));
    
    this.offset += size;
    console.log("Read string %s (%i)", string, size);
    return string;
  }
}

class MessageHandler {
  constructor() {
    this.listeners = {};
  }

  onMessage(message) {
    let opcode = message.readString();
    let handled = false;

    for (let listenerName in this.listeners) {
      if (opcode == listenerName) {
        let listener = this.listeners[listenerName];
        listener(message);
        handled = true;
        break;
      }
    }

    if (!handled)
      console.log("Unknown opcode %s!", opcode);
  }

  addListener(name, callback) {
    if (!(name in this.listeners)) {
      console.log("Successfully added a listener for '%s' message!", name);
      this.listeners[name] = callback;
    } else {
      console.error("Trying to add a listener '%s' that already exists!", name);
    }
  }
}

class Vector3 {
  constructor(x = 0, y = 0, z = 0) {
    this.x = x;
    this.y = y;
    this.z = z;
  }
}

class BufferWriter {
  constructor() {
    this.buffer = null;
  }

  addBuffer(buffer) {
    if (this.buffer) this.buffer = Buffer.concat([this.buffer, buffer]);
    else this.buffer = buffer;
  }

  writeInt8(value) {
    let buffer = Buffer.alloc(1);
    buffer.writeInt8(value);
    this.addBuffer(buffer);
  }

  writeUInt8(value) {
    let buffer = Buffer.alloc(1);
    buffer.writeUInt8(value);
    this.addBuffer(buffer);
  }

  writeInt32(value) {
    let buffer = Buffer.alloc(4);
    buffer.writeInt32BE(value);
    this.addBuffer(buffer);
  }

  writeFloat(value) {
    let buffer = Buffer.alloc(4);
    buffer.writeFloatLE(value);
    this.addBuffer(buffer);
  }

  writeString(value) {
    let buffer = Buffer.alloc(4);
    buffer.writeUint32BE(value.length);
    this.addBuffer(buffer);
    this.addBuffer(Buffer.from(value, 'ascii'));
  }
}

class User {
  constructor(name, socket, trailLength, trailRed, trailGreen, trailBlue, ghostRed, ghostGreen, ghostBlue) {
    this.name = name;
    this.socket = socket;
    this.mapname = "unknown";
    this.trailLength = trailLength;
    this.trailRed = trailRed;
    this.trailGreen = trailGreen;
    this.trailBlue = trailBlue;
    this.ghostRed = ghostRed;
    this.ghostGreen = ghostGreen;
    this.ghostBlue = ghostBlue;
    this.position = new Vector3(0, 0, 0);
    this.velocity = new Vector3(0, 0, 0);
    this.pitch = 0;
    this.yaw = 0;
  }

  updateInfo(mapname, position, velocity, pitch, yaw) {
    this.mapname = mapname;
    this.position = position;
    this.velocity = velocity;
    this.pitch = pitch;
    this.yaw = yaw;
  }

  createConnectBuffer() {
    let writer = new BufferWriter();

    writer.writeInt8(0);
    writer.writeString(this.name);
    writer.writeUInt8(this.trailLength);
    writer.writeUInt8(this.trailRed);
    writer.writeUInt8(this.trailGreen);
    writer.writeUInt8(this.trailBlue);
    writer.writeUInt8(this.ghostRed);
    writer.writeUInt8(this.ghostGreen);
    writer.writeUInt8(this.ghostBlue);

    return writer.buffer;
  }

  createDisconnectBuffer() {
    let writer = new BufferWriter();

    writer.writeInt8(4);
    writer.writeString(this.name);

    return writer.buffer;
  }

  createInfoBuffer() {
    let writer = new BufferWriter();

    writer.writeInt8(1);
    writer.writeString(this.name);
    writer.writeString(this.mapname);
    writer.writeFloat(this.velocity.x);
    writer.writeFloat(this.velocity.y);
    writer.writeFloat(this.velocity.z);
    writer.writeFloat(this.position.x);
    writer.writeFloat(this.position.y);
    writer.writeFloat(this.position.z);
    writer.writeFloat(this.pitch);
    writer.writeFloat(this.yaw);

    return writer.buffer;
  }
}

class UserManager {
  constructor() {
    this.users = { };
  }

  registerUser(name, socket, trailLength, trailRed, trailGreen, trailBlue, ghostRed, ghostGreen, ghostBlue) {
    if (!this.userExists(name)) {
      this.users[name] = new User(name, socket, trailLength, trailRed, trailGreen, trailBlue, ghostRed, ghostGreen, ghostBlue);
      console.log("Successfully registered user '%s'!", name);
    } else {
      console.log("Trying to register an already existing user '%s'!", name);
    }

    return this.users[name];
  }

  unregisterUser(name) {
    if (this.userExists(name)) {
      delete this.users[name];
      console.log("Successfully unregistered user '%s'!", name);
    } else {
      console.log("Trying to unregister user '%s' that doesn't exist!", name);
    }
  }

  getUser(name) {
    return this.users[name] ?? null;
  }

  userExists(name) {
    return (name in this.users);
  }
}

const userManager = new UserManager();
const messageHandler = new MessageHandler();
const server = dgram.createSocket("udp4");

const registerUser = (username, socket, trailLength, trailRed, trailGreen, trailBlue, ghostRed, ghostGreen, ghostBlue) => {
  const connectedUser = userManager.registerUser(username, socket, trailLength, trailRed, trailGreen, trailBlue, ghostRed, ghostGreen, ghostBlue);
  const connectInfoBuffer = connectedUser.createConnectBuffer();
  
  // Send info about the connect to other users
  for (let name in userManager.users) {
    if (name == username) continue;

    let otherUser = userManager.users[name];
    server.send(connectInfoBuffer, otherUser.socket.port, otherUser.socket.address);
  }

  // Send info about the connect to other users
  for (let name in userManager.users) {
    if (name == username) continue;

    let otherUser = userManager.users[name];
    server.send(otherUser.createConnectBuffer(), connectedUser.socket.port, connectedUser.socket.address);
  }
}

messageHandler.addListener('c', (message) => {
  // Connect command
  let username = message.readString();
  let trailLength = message.readUInt8();
  let trailRed = message.readUInt8();
  let trailGreen = message.readUInt8();
  let trailBlue = message.readUInt8();
  let ghostRed = message.readUInt8();
  let ghostGreen = message.readUInt8();
  let ghostBlue = message.readUInt8();

  registerUser(username, message.socket, trailLength, trailRed, trailGreen, trailBlue, ghostRed, ghostGreen, ghostBlue);
});

messageHandler.addListener('l', (message) => {
  // Line command
  let username = message.readString();
  let mapname = message.readString();
  let velocity = new Vector3(message.readFloat(), message.readFloat(), message.readFloat());
  let position = new Vector3(message.readFloat(), message.readFloat(), message.readFloat());
  let pitch = message.readFloat();
  let yaw = message.readFloat();

  let updatedUser = userManager.getUser(username);

  if (updatedUser) {
    updatedUser.updateInfo(mapname, position, velocity, pitch, yaw);
    let userInfoBuffer = updatedUser.createInfoBuffer();
    
    console.log(`Updated user ${username}`, updatedUser);

    // Send info about the update to other users
    for (let name in userManager.users) {
      if (name == username) continue;

      let otherUser = userManager.users[name];
      server.send(userInfoBuffer, otherUser.socket.port, otherUser.socket.address);
    }
  }
});

messageHandler.addListener('d', (message) => {
  // Disconnect command
  let username = message.readString();

  const disconnectedUser = userManager.getUser(username);

  if (disconnectedUser) {
    userManager.unregisterUser(username);
    const disconnectEventBuffer = disconnectedUser.createDisconnectBuffer();
  
    // Send info about the disconnect to other users
    for (let name in userManager.users) {
      if (name == username) continue;
  
      let otherUser = userManager.users[name];
      server.send(disconnectEventBuffer, otherUser.socket.port, otherUser.socket.address);
    }
  }
});

server.on("message", function (buffer, socket) {
  let message = new Message(buffer, socket);
  messageHandler.onMessage(message);
});

//emits when socket is ready and listening for datagram msgs
server.on("listening", function () {
  var address = server.address();
  var port = address.port;
  var family = address.family;
  var ipaddr = address.address;
  console.log("Server is listening at port " + port);
  console.log("Server ip: " + ipaddr);
  console.log("Server is IP4/IP6: " + family);
});

// emits when any error occurs
server.on("error", function (error) {
  console.log("Error: " + error);
  server.close();
});

//emits after the socket is closed using socket.close();
server.on("close", function () {
  console.log("Socket is closed !");
});

server.bind(22228);
