package io.ossia;
import com.sun.jna.Pointer;

public class Device implements AutoCloseable
{
  public Device(Protocol p, String n)
  {
    if(p != null && p.impl != null)
      impl = Ossia.INSTANCE.ossia_device_create(p.impl, n);
    if(impl != null)
      setEcho(true);
  }

  /**
   * Whether the value a client writes is sent to the other clients that
   * listen to it; never to the one that wrote it. True unless said otherwise.
   */
  public void setEcho(boolean echo) {
    Ossia.INSTANCE.ossia_device_set_echo(impl, echo ? 1 : 0);
  }

  @Override
  public void close() {
    if(impl != null)
      Ossia.INSTANCE.ossia_device_free(impl);
  }

  public boolean update()
  {
    return Ossia.INSTANCE.ossia_device_update_namespace(impl) != 0;
  }

  public Node getRootNode() {
    return new Node(Ossia.INSTANCE.ossia_device_get_root_node(impl));
  }

  Pointer impl;
}
